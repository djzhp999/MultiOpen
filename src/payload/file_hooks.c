/*
 * File hooks.
 *
 *   fileStrongMode: for opens whose path ends with a configured lock-file
 *   suffix (.lock, .pid, .mutex by default) add FILE_SHARE_READ|WRITE|DELETE
 *   and strip FILE_OPEN_REQUIRING_OPLOCK so a second instance can open the
 *   lock file the first one holds.
 *
 *   namedObjects: named pipes are created through NtCreateNamedPipeFile (hooked
 *   in nt_hooks.c) and opened by clients through NtCreateFile/NtOpenFile. The
 *   client side must get the same group suffix, otherwise the server's own
 *   client (e.g. Chromium/Mojo creates a pipe pair inside one process) fails to
 *   connect and the application hangs on a loading spinner.
 */
#include "payload.h"

typedef LONG (NTAPI *PFN_NtCreateFile)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *,
                                       MO_IO_STATUS_BLOCK *, PLARGE_INTEGER, ULONG, ULONG, ULONG,
                                       ULONG, PVOID, ULONG);
typedef LONG (NTAPI *PFN_NtOpenFile)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *,
                                     MO_IO_STATUS_BLOCK *, ULONG, ULONG);

static PFN_NtCreateFile real_NtCreateFile;
static PFN_NtOpenFile real_NtOpenFile;

#define MO_FILE_OPEN_REQUIRING_OPLOCK 0x00010000u

static ULONG strong_share(ULONG share)
{
    return share | FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
}

static BOOL is_pipe_path(const WCHAR *name)
{
    if (!name) {
        return FALSE;
    }
    return mo_starts_with_ci(name, L"\\??\\pipe\\") ||
           mo_starts_with_ci(name, L"\\Device\\NamedPipe\\") ||
           mo_starts_with_ci(name, L"\\\\.\\pipe\\");
}

static LONG NTAPI hook_NtCreateFile(
    PHANDLE FileHandle, ACCESS_MASK DesiredAccess, MO_OBJECT_ATTRIBUTES *ObjectAttributes,
    MO_IO_STATUS_BLOCK *IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes,
    ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength)
{
    MO_OBJECT_ATTRIBUTES oa2;
    MO_UNICODE_STRING us;
    WCHAR namebuf[MO_MAX_WNAME];
    MO_OBJECT_ATTRIBUTES *useOa = ObjectAttributes;
    const WCHAR *name = (ObjectAttributes && ObjectAttributes->ObjectName) ?
                        ObjectAttributes->ObjectName->Buffer : NULL;
    BOOL renamed = FALSE;
    BOOL changed = FALSE;

    if ((g_mo.hooks & MO_HOOK_NAMED_OBJECTS) && is_pipe_path(name) &&
        mo_rewrite_object_attrs(ObjectAttributes, &oa2, &us, namebuf, MO_MAX_WNAME)) {
        useOa = &oa2;
        renamed = TRUE;
        changed = TRUE;
    }
    if ((g_mo.hooks & MO_HOOK_FILE_STRONG) && mo_name_has_strong_suffix(name)) {
        ShareAccess = strong_share(ShareAccess);
        CreateOptions &= ~MO_FILE_OPEN_REQUIRING_OPLOCK;
        changed = TRUE;
    }
    LONG status = real_NtCreateFile(FileHandle, DesiredAccess, useOa, IoStatusBlock,
                                    AllocationSize, FileAttributes, ShareAccess, CreateDisposition,
                                    CreateOptions, EaBuffer, EaLength);
    if (changed) {
        mo_diag_record(MO_HOOKID_NT_CREATE_FILE, name, status);
    }
    (void)renamed;
    return status;
}

static LONG NTAPI hook_NtOpenFile(
    PHANDLE FileHandle, ACCESS_MASK DesiredAccess, MO_OBJECT_ATTRIBUTES *ObjectAttributes,
    MO_IO_STATUS_BLOCK *IoStatusBlock, ULONG ShareAccess, ULONG OpenOptions)
{
    MO_OBJECT_ATTRIBUTES oa2;
    MO_UNICODE_STRING us;
    WCHAR namebuf[MO_MAX_WNAME];
    MO_OBJECT_ATTRIBUTES *useOa = ObjectAttributes;
    const WCHAR *name = (ObjectAttributes && ObjectAttributes->ObjectName) ?
                        ObjectAttributes->ObjectName->Buffer : NULL;
    BOOL changed = FALSE;

    if ((g_mo.hooks & MO_HOOK_NAMED_OBJECTS) && is_pipe_path(name) &&
        mo_rewrite_object_attrs(ObjectAttributes, &oa2, &us, namebuf, MO_MAX_WNAME)) {
        useOa = &oa2;
        changed = TRUE;
    }
    if ((g_mo.hooks & MO_HOOK_FILE_STRONG) && mo_name_has_strong_suffix(name)) {
        ShareAccess = strong_share(ShareAccess);
        OpenOptions &= ~MO_FILE_OPEN_REQUIRING_OPLOCK;
        changed = TRUE;
    }
    LONG status = real_NtOpenFile(FileHandle, DesiredAccess, useOa, IoStatusBlock,
                                  ShareAccess, OpenOptions);
    if (changed) {
        mo_diag_record(MO_HOOKID_NT_OPEN_FILE, name, status);
    }
    return status;
}

BOOL mo_install_file_hooks(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return FALSE;
    }
    mo_hook_install((void **)&real_NtCreateFile, (LPVOID)hook_NtCreateFile, ntdll, "NtCreateFile");
    mo_hook_install((void **)&real_NtOpenFile, (LPVOID)hook_NtOpenFile, ntdll, "NtOpenFile");
    return TRUE;
}
