/*
 * File hooks (strong mode).
 *
 * For opens whose path ends with a configured lock-file suffix (.lock, .pid,
 * .mutex by default) we add FILE_SHARE_READ|WRITE|DELETE and strip
 * FILE_OPEN_REQUIRING_OPLOCK, so a second instance can open the lock file the
 * first one holds.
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

static LONG NTAPI hook_NtCreateFile(
    PHANDLE FileHandle, ACCESS_MASK DesiredAccess, MO_OBJECT_ATTRIBUTES *ObjectAttributes,
    MO_IO_STATUS_BLOCK *IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes,
    ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength)
{
    const WCHAR *name = (ObjectAttributes && ObjectAttributes->ObjectName) ?
                        ObjectAttributes->ObjectName->Buffer : NULL;
    if (mo_name_has_strong_suffix(name)) {
        ShareAccess = strong_share(ShareAccess);
        CreateOptions &= ~MO_FILE_OPEN_REQUIRING_OPLOCK;
    }
    LONG status = real_NtCreateFile(FileHandle, DesiredAccess, ObjectAttributes, IoStatusBlock,
                                    AllocationSize, FileAttributes, ShareAccess, CreateDisposition,
                                    CreateOptions, EaBuffer, EaLength);
    if (mo_name_has_strong_suffix(name)) {
        mo_diag_record(MO_HOOKID_NT_CREATE_FILE, name, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenFile(
    PHANDLE FileHandle, ACCESS_MASK DesiredAccess, MO_OBJECT_ATTRIBUTES *ObjectAttributes,
    MO_IO_STATUS_BLOCK *IoStatusBlock, ULONG ShareAccess, ULONG OpenOptions)
{
    const WCHAR *name = (ObjectAttributes && ObjectAttributes->ObjectName) ?
                        ObjectAttributes->ObjectName->Buffer : NULL;
    if (mo_name_has_strong_suffix(name)) {
        ShareAccess = strong_share(ShareAccess);
        OpenOptions &= ~MO_FILE_OPEN_REQUIRING_OPLOCK;
    }
    LONG status = real_NtOpenFile(FileHandle, DesiredAccess, ObjectAttributes, IoStatusBlock,
                                  ShareAccess, OpenOptions);
    if (mo_name_has_strong_suffix(name)) {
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
