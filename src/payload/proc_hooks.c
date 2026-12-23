/*
 * Process hooks:
 *   NtOpenProcess          - drop PROCESS_TERMINATE (denyTerminate switch)
 *   NtQuerySystemInformation - remove matching processes from the snapshot
 *                              (hideFromEnum switch), keeping ourselves and
 *                              all of our descendants visible.
 */
#include "payload.h"

typedef LONG (NTAPI *PFN_NtOpenProcess)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, MO_CLIENT_ID *);
typedef LONG (NTAPI *PFN_NtQuerySystemInformation)(ULONG, PVOID, ULONG, PULONG);

static PFN_NtOpenProcess real_NtOpenProcess;
static PFN_NtQuerySystemInformation real_NtQuerySystemInformation;

#define MO_SYSTEM_PROCESS_INFORMATION 5

#ifdef _WIN64
#define MO_SPI_IMAGE_OFFSET 0x38
#define MO_SPI_PID_OFFSET   0x50
#define MO_SPI_PPID_OFFSET  0x58
#else
#define MO_SPI_IMAGE_OFFSET 0x38
#define MO_SPI_PID_OFFSET   0x44
#define MO_SPI_PPID_OFFSET  0x48
#endif

typedef struct _MO_PROC_ENTRY {
    BYTE *base;
    ULONG pid;
    ULONG ppid;
    MO_UNICODE_STRING *image;
} MO_PROC_ENTRY;

static LONG NTAPI hook_NtOpenProcess(PHANDLE ProcessHandle, ACCESS_MASK DesiredAccess,
                                     MO_OBJECT_ATTRIBUTES *ObjectAttributes,
                                     MO_CLIENT_ID *ClientId)
{
    ULONG targetPid = 0;
    BOOL cleared = FALSE;
    if (ClientId && ClientId->UniqueProcess) {
        targetPid = (ULONG)(ULONG_PTR)ClientId->UniqueProcess;
    }
    if (targetPid != GetCurrentProcessId() && (DesiredAccess & PROCESS_TERMINATE)) {
        DesiredAccess &= ~(ACCESS_MASK)PROCESS_TERMINATE;
        cleared = TRUE;
    }
    LONG status = real_NtOpenProcess(ProcessHandle, DesiredAccess, ObjectAttributes, ClientId);
    if (cleared) {
        mo_diag_record(MO_HOOKID_NT_OPEN_PROCESS, NULL, status);
    }
    return status;
}

static BOOL image_matches_hide_name(const MO_UNICODE_STRING *image)
{
    if (!image || !image->Buffer || image->Length == 0 || !g_mo.hideName[0]) {
        return FALSE;
    }
    if (mo_wcsicmp(mo_basename(image->Buffer), g_mo.hideName) == 0) {
        return TRUE;
    }
    return mo_wcsicmp(image->Buffer, g_mo.hideName) == 0;
}

static void filter_process_snapshot(PVOID buffer, ULONG length)
{
    MO_PROC_ENTRY *entries;
    BYTE *kept;
    BYTE *p;
    ULONG remaining;
    ULONG count = 0;
    ULONG maxEntries;
    ULONG selfPid = GetCurrentProcessId();
    BOOL changed;

    if (!buffer || length < 0x60) {
        return;
    }

    maxEntries = length / 0x40 + 1;
    if (maxEntries > 16384) {
        maxEntries = 16384;
    }
    entries = (MO_PROC_ENTRY *)HeapAlloc(GetProcessHeap(), 0, maxEntries * sizeof(MO_PROC_ENTRY));
    kept = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, maxEntries);
    if (!entries || !kept) {
        if (entries) {
            HeapFree(GetProcessHeap(), 0, entries);
        }
        if (kept) {
            HeapFree(GetProcessHeap(), 0, kept);
        }
        return;
    }

    p = (BYTE *)buffer;
    remaining = length;
    while (remaining >= 0x60 && count < maxEntries) {
        ULONG next = *(ULONG *)p;
        MO_PROC_ENTRY *e = &entries[count++];
        e->base = p;
        e->image = (MO_UNICODE_STRING *)(p + MO_SPI_IMAGE_OFFSET);
        e->pid = *(ULONG *)(p + MO_SPI_PID_OFFSET);
        e->ppid = *(ULONG *)(p + MO_SPI_PPID_OFFSET);
        if (next == 0) {
            break;
        }
        if (next < 0x40 || next > remaining) {
            count--; /* malformed tail: ignore it */
            break;
        }
        p += next;
        remaining -= next;
    }
    if (count == 0) {
        HeapFree(GetProcessHeap(), 0, entries);
        HeapFree(GetProcessHeap(), 0, kept);
        return;
    }

    for (ULONG i = 0; i < count; i++) {
        if (entries[i].pid == selfPid) {
            kept[i] = 1;
        }
    }
    /* Mark every descendant of the current process so we never hide our own tree. */
    do {
        changed = FALSE;
        for (ULONG i = 0; i < count; i++) {
            if (kept[i]) {
                continue;
            }
            for (ULONG j = 0; j < count; j++) {
                if (kept[j] && entries[i].ppid == entries[j].pid) {
                    kept[i] = 1;
                    changed = TRUE;
                    break;
                }
            }
        }
    } while (changed);

    /*
     * Also keep our ancestors visible: a child process (injected by the
     * CreateProcess hook) must still be able to see its parent, which usually
     * has the same image name as the child. Ancestors are marked after the
     * descendant propagation so their other children (siblings of this
     * process, e.g. other multi-open instances) remain hidden.
     */
    {
        DWORD cur = selfPid;
        for (int depth = 0; depth < 32; depth++) {
            DWORD parent = 0;
            BOOL found = FALSE;
            for (ULONG i = 0; i < count; i++) {
                if (entries[i].pid == cur) {
                    parent = entries[i].ppid;
                    found = TRUE;
                    break;
                }
            }
            if (!found || parent == 0 || parent == cur) {
                break;
            }
            for (ULONG i = 0; i < count; i++) {
                if (entries[i].pid == parent) {
                    kept[i] = 1;
                    break;
                }
            }
            cur = parent;
        }
    }

    /* Unlink hidden entries in place: kept entries never move, so all internal
     * pointers (ImageName.Buffer, thread arrays) stay valid. */
    {
        BYTE *prev = NULL;
        for (ULONG i = 0; i < count; i++) {
            BYTE *cur = entries[i].base;
            ULONG next = *(ULONG *)cur;
            BOOL hide = !kept[i] && image_matches_hide_name(entries[i].image);
            if (hide && prev != NULL) {
                ULONG prevNext = *(ULONG *)prev;
                if (next == 0) {
                    *(ULONG *)prev = 0;
                } else {
                    *(ULONG *)prev = prevNext + next;
                }
                /* prev stays the same: the following entry is relative to prev now. */
            } else {
                prev = cur;
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, entries);
    HeapFree(GetProcessHeap(), 0, kept);
}

static LONG NTAPI hook_NtQuerySystemInformation(ULONG SystemInformationClass,
                                                PVOID SystemInformation,
                                                ULONG SystemInformationLength,
                                                PULONG ReturnLength)
{
    LONG status = real_NtQuerySystemInformation(SystemInformationClass, SystemInformation,
                                                SystemInformationLength, ReturnLength);
    if (status == 0 && SystemInformationClass == MO_SYSTEM_PROCESS_INFORMATION &&
        SystemInformation && SystemInformationLength >= 0x60) {
        filter_process_snapshot(SystemInformation, SystemInformationLength);
    }
    return status;
}

BOOL mo_install_proc_hooks(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return FALSE;
    }
    if (g_mo.hooks & MO_HOOK_DENY_TERMINATE) {
        mo_hook_install((void **)&real_NtOpenProcess, (LPVOID)hook_NtOpenProcess,
                        ntdll, "NtOpenProcess");
    }
    if (g_mo.hooks & MO_HOOK_HIDE_FROM_ENUM) {
        mo_hook_install((void **)&real_NtQuerySystemInformation,
                        (LPVOID)hook_NtQuerySystemInformation,
                        ntdll, "NtQuerySystemInformation");
    }
    return TRUE;
}
