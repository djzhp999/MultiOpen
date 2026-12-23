/*
 * Registry hooks: NtCreateKey / NtOpenKey / NtOpenKeyEx.
 *
 * The key path gets the group suffix appended. HKLM (\Registry\Machine) and
 * \Registry\System are intentionally left alone: renaming machine-wide keys
 * would either fail with access denied or create keys outside the user's
 * profile. Relative names (RootDirectory != NULL) and HKCU paths are renamed.
 */
#include "payload.h"

typedef LONG (NTAPI *PFN_NtCreateKey)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, ULONG,
                                      MO_UNICODE_STRING *, ULONG, PULONG);
typedef LONG (NTAPI *PFN_NtOpenKey)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *);
typedef LONG (NTAPI *PFN_NtOpenKeyEx)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, ULONG);

static PFN_NtCreateKey real_NtCreateKey;
static PFN_NtOpenKey real_NtOpenKey;
static PFN_NtOpenKeyEx real_NtOpenKeyEx;

static BOOL registry_name_is_isolatable(const WCHAR *name, HANDLE root)
{
    if (!name || !name[0]) {
        return FALSE;
    }
    if (name[0] == L'\\') {
        if (mo_starts_with_ci(name, L"\\Registry\\Machine\\") ||
            mo_starts_with_ci(name, L"\\Registry\\System\\")) {
            return FALSE;
        }
        return TRUE;
    }
    /* Relative to a root handle: user hives are the common case. */
    return root != NULL;
}

static const WCHAR *attr_name(const MO_OBJECT_ATTRIBUTES *oa)
{
    if (!oa || !oa->ObjectName) {
        return NULL;
    }
    return oa->ObjectName->Buffer;
}

#define MO_REG_REWRITE_BEGIN(name)                                    \
    MO_OBJECT_ATTRIBUTES oa2;                                         \
    MO_UNICODE_STRING us;                                             \
    WCHAR namebuf[MO_MAX_WNAME];                                      \
    MO_OBJECT_ATTRIBUTES *useOa = ObjectAttributes;                   \
    const WCHAR *origName = attr_name(ObjectAttributes);              \
    if (ObjectAttributes && registry_name_is_isolatable(origName, ObjectAttributes->RootDirectory) && \
        mo_rewrite_object_attrs(ObjectAttributes, &oa2, &us, namebuf, MO_MAX_WNAME)) { \
        useOa = &oa2;                                                 \
    }

static LONG NTAPI hook_NtCreateKey(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess,
                                   MO_OBJECT_ATTRIBUTES *ObjectAttributes, ULONG TitleIndex,
                                   MO_UNICODE_STRING *ClassName, ULONG CreateOptions,
                                   PULONG Disposition)
{
    MO_REG_REWRITE_BEGIN(name)
    LONG status = real_NtCreateKey(KeyHandle, DesiredAccess, useOa, TitleIndex, ClassName,
                                   CreateOptions, Disposition);
    mo_diag_record(MO_HOOKID_NT_CREATE_KEY, origName, status);
    return status;
}

static LONG NTAPI hook_NtOpenKey(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess,
                                 MO_OBJECT_ATTRIBUTES *ObjectAttributes)
{
    MO_REG_REWRITE_BEGIN(name)
    LONG status = real_NtOpenKey(KeyHandle, DesiredAccess, useOa);
    mo_diag_record(MO_HOOKID_NT_OPEN_KEY, origName, status);
    return status;
}

static LONG NTAPI hook_NtOpenKeyEx(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess,
                                   MO_OBJECT_ATTRIBUTES *ObjectAttributes, ULONG OpenOptions)
{
    MO_REG_REWRITE_BEGIN(name)
    LONG status = real_NtOpenKeyEx(KeyHandle, DesiredAccess, useOa, OpenOptions);
    mo_diag_record(MO_HOOKID_NT_OPEN_KEY_EX, origName, status);
    return status;
}

BOOL mo_install_reg_hooks(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return FALSE;
    }
    mo_hook_install((void **)&real_NtCreateKey, (LPVOID)hook_NtCreateKey, ntdll, "NtCreateKey");
    mo_hook_install((void **)&real_NtOpenKey, (LPVOID)hook_NtOpenKey, ntdll, "NtOpenKey");
    mo_hook_install((void **)&real_NtOpenKeyEx, (LPVOID)hook_NtOpenKeyEx, ntdll, "NtOpenKeyEx");
    return TRUE;
}
