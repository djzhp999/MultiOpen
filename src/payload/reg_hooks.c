/*
 * Registry hooks: NtCreateKey / NtOpenKey / NtOpenKeyEx.
 *
 * The key path gets the group suffix appended. Machine-wide hives and hive
 * roots are never touched: Windows itself opens "\Registry\Machine" and
 * "\Registry\User\<SID>" through these functions, and renaming those breaks
 * basic Win32 initialization. Only user-writable subkeys below a hive root are
 * renamed.
 */
#include "payload.h"

typedef LONG (NTAPI *PFN_NtCreateKey)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, ULONG,
                                      MO_UNICODE_STRING *, ULONG, PULONG);
typedef LONG (NTAPI *PFN_NtOpenKey)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *);
typedef LONG (NTAPI *PFN_NtOpenKeyEx)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, ULONG);

static PFN_NtCreateKey real_NtCreateKey;
static PFN_NtOpenKey real_NtOpenKey;
static PFN_NtOpenKeyEx real_NtOpenKeyEx;

static BOOL reg_under_or_equal(const WCHAR *name, const WCHAR *prefix)
{
    size_t len = mo_wcslen(prefix);
    if (!name || mo_wcsnicmp(name, prefix, len) != 0) {
        return FALSE;
    }
    return name[len] == 0 || name[len] == L'\\';
}

/* Windows/component settings that should stay readable/writable by the app. */
static BOOL registry_relative_is_system(const WCHAR *name)
{
    return reg_under_or_equal(name, L"Software\\Microsoft") ||
           reg_under_or_equal(name, L"Software\\Classes") ||
           reg_under_or_equal(name, L"Software\\Policies") ||
           reg_under_or_equal(name, L"Software\\Windows") ||
           reg_under_or_equal(name, L"System") ||
           reg_under_or_equal(name, L"Environment") ||
           reg_under_or_equal(name, L"Control Panel") ||
           reg_under_or_equal(name, L"Network");
}

static BOOL registry_name_is_isolatable(const WCHAR *name, HANDLE root)
{
    const WCHAR *rest;

    if (!name || !name[0]) {
        return FALSE;
    }

    if (name[0] != L'\\') {
        /* Relative to a root key handle (commonly HKCU). Need at least one
         * subkey component, and skip well-known system settings. */
        if (!root || mo_wcschr(name, L'\\') == NULL) {
            return FALSE;
        }
        return !registry_relative_is_system(name);
    }

    if (reg_under_or_equal(name, L"\\Registry\\Machine") ||
        reg_under_or_equal(name, L"\\Registry\\System")) {
        return FALSE;
    }

    if (reg_under_or_equal(name, L"\\Registry\\User")) {
        rest = name + mo_wcslen(L"\\Registry\\User");
        if (*rest == 0) {
            return FALSE; /* \Registry\User */
        }
        rest++; /* skip the backslash */
        if (*rest == 0) {
            return FALSE;
        }
        /* \Registry\User\<SID> and \Registry\User\.Default are hive roots. */
        return mo_wcschr(rest, L'\\') != NULL;
    }

    if (reg_under_or_equal(name, L"\\Registry\\A")) {
        rest = name + mo_wcslen(L"\\Registry\\A");
        if (*rest == 0) {
            return FALSE;
        }
        rest++;
        if (*rest == 0) {
            return FALSE;
        }
        return mo_wcschr(rest, L'\\') != NULL;
    }

    return FALSE;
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
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_CREATE_KEY, origName, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenKey(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess,
                                 MO_OBJECT_ATTRIBUTES *ObjectAttributes)
{
    MO_REG_REWRITE_BEGIN(name)
    LONG status = real_NtOpenKey(KeyHandle, DesiredAccess, useOa);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_OPEN_KEY, origName, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenKeyEx(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess,
                                   MO_OBJECT_ATTRIBUTES *ObjectAttributes, ULONG OpenOptions)
{
    MO_REG_REWRITE_BEGIN(name)
    LONG status = real_NtOpenKeyEx(KeyHandle, DesiredAccess, useOa, OpenOptions);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_OPEN_KEY_EX, origName, status);
    }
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
