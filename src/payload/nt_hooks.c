/*
 * ntdll named-object hooks: the NtCreate and NtOpen pairs for Mutant, Event,
 * Semaphore, Section and Timer, plus NtCreateNamedPipeFile.
 *
 * Every hook appends the per-instance group suffix ("_G<group>") to the
 * OBJECT_ATTRIBUTES name, so two instances can each own "their" object while
 * the target program keeps using the original name.
 */
#include "payload.h"

typedef LONG (NTAPI *PFN_NtCreateMutant)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, BOOLEAN);
typedef LONG (NTAPI *PFN_NtOpenMutant)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *);
typedef LONG (NTAPI *PFN_NtCreateEvent)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, ULONG, BOOLEAN);
typedef LONG (NTAPI *PFN_NtOpenEvent)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *);
typedef LONG (NTAPI *PFN_NtCreateSemaphore)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, LONG, LONG);
typedef LONG (NTAPI *PFN_NtOpenSemaphore)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *);
typedef LONG (NTAPI *PFN_NtCreateSection)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, PLARGE_INTEGER, ULONG, ULONG, HANDLE);
typedef LONG (NTAPI *PFN_NtOpenSection)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *);
typedef LONG (NTAPI *PFN_NtCreateTimer)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *, ULONG);
typedef LONG (NTAPI *PFN_NtOpenTimer)(PHANDLE, ACCESS_MASK, MO_OBJECT_ATTRIBUTES *);
typedef LONG (NTAPI *PFN_NtCreateNamedPipeFile)(PHANDLE, ULONG, MO_OBJECT_ATTRIBUTES *, MO_IO_STATUS_BLOCK *,
                                                ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG,
                                                ULONG, PLARGE_INTEGER);

static PFN_NtCreateMutant real_NtCreateMutant;
static PFN_NtOpenMutant real_NtOpenMutant;
static PFN_NtCreateEvent real_NtCreateEvent;
static PFN_NtOpenEvent real_NtOpenEvent;
static PFN_NtCreateSemaphore real_NtCreateSemaphore;
static PFN_NtOpenSemaphore real_NtOpenSemaphore;
static PFN_NtCreateSection real_NtCreateSection;
static PFN_NtOpenSection real_NtOpenSection;
static PFN_NtCreateTimer real_NtCreateTimer;
static PFN_NtOpenTimer real_NtOpenTimer;
static PFN_NtCreateNamedPipeFile real_NtCreateNamedPipeFile;

static const WCHAR *attr_name(const MO_OBJECT_ATTRIBUTES *oa)
{
    if (!oa || !oa->ObjectName || !oa->ObjectName->Buffer) {
        return NULL;
    }
    return oa->ObjectName->Buffer;
}

#define MO_REWRITE_BEGIN(name)                                       \
    MO_OBJECT_ATTRIBUTES oa2;                                        \
    MO_UNICODE_STRING us;                                            \
    WCHAR namebuf[MO_MAX_WNAME];                                     \
    MO_OBJECT_ATTRIBUTES *useOa = ObjectAttributes;                  \
    const WCHAR *origName = attr_name(ObjectAttributes);             \
    if (mo_rewrite_object_attrs(ObjectAttributes, &oa2, &us, namebuf, MO_MAX_WNAME)) { \
        useOa = &oa2;                                                \
    }

/* ---- Mutants ---- */

static LONG NTAPI hook_NtCreateMutant(PHANDLE MutantHandle, ACCESS_MASK DesiredAccess,
                                      MO_OBJECT_ATTRIBUTES *ObjectAttributes, BOOLEAN InitialOwner)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtCreateMutant(MutantHandle, DesiredAccess, useOa, InitialOwner);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_CREATE_MUTANT, origName, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenMutant(PHANDLE MutantHandle, ACCESS_MASK DesiredAccess,
                                    MO_OBJECT_ATTRIBUTES *ObjectAttributes)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtOpenMutant(MutantHandle, DesiredAccess, useOa);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_OPEN_MUTANT, origName, status);
    }
    return status;
}

/* ---- Events ---- */

static LONG NTAPI hook_NtCreateEvent(PHANDLE EventHandle, ACCESS_MASK DesiredAccess,
                                     MO_OBJECT_ATTRIBUTES *ObjectAttributes,
                                     ULONG EventType, BOOLEAN InitialState)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtCreateEvent(EventHandle, DesiredAccess, useOa, EventType, InitialState);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_CREATE_EVENT, origName, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenEvent(PHANDLE EventHandle, ACCESS_MASK DesiredAccess,
                                   MO_OBJECT_ATTRIBUTES *ObjectAttributes)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtOpenEvent(EventHandle, DesiredAccess, useOa);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_OPEN_EVENT, origName, status);
    }
    return status;
}

/* ---- Semaphores ---- */

static LONG NTAPI hook_NtCreateSemaphore(PHANDLE SemaphoreHandle, ACCESS_MASK DesiredAccess,
                                         MO_OBJECT_ATTRIBUTES *ObjectAttributes,
                                         LONG InitialCount, LONG MaximumCount)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtCreateSemaphore(SemaphoreHandle, DesiredAccess, useOa, InitialCount, MaximumCount);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_CREATE_SEMAPHORE, origName, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenSemaphore(PHANDLE SemaphoreHandle, ACCESS_MASK DesiredAccess,
                                       MO_OBJECT_ATTRIBUTES *ObjectAttributes)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtOpenSemaphore(SemaphoreHandle, DesiredAccess, useOa);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_OPEN_SEMAPHORE, origName, status);
    }
    return status;
}

/* ---- Sections (skip KnownDlls, which must keep their real names) ---- */

static BOOL is_known_dlls_section(const MO_OBJECT_ATTRIBUTES *oa)
{
    const WCHAR *name = attr_name(oa);
    if (!name) {
        return FALSE;
    }
    if (mo_starts_with_ci(name, L"\\KnownDlls\\")) {
        return TRUE;
    }
    /* \Sessions\<n>\KnownDlls\... or similar fully qualified names. */
    {
        const WCHAR *p = name;
        while (*p) {
            if (*p == L'\\' && mo_starts_with_ci(p, L"\\KnownDlls\\")) {
                return TRUE;
            }
            p++;
        }
    }
    return FALSE;
}

static BOOL section_keeps_original(const MO_OBJECT_ATTRIBUTES *oa)
{
    const WCHAR *name = attr_name(oa);
    size_t len;

    if (!name || !name[0]) {
        return TRUE; /* unnamed section: nothing to rename */
    }
    if (is_known_dlls_section(oa)) {
        return TRUE;
    }
    /* Relative single-component names (e.g. "shcore.dll" under the KnownDlls
     * directory handle) belong to the loader and must not be renamed. */
    if (oa && oa->RootDirectory != NULL && mo_wcschr(name, L'\\') == NULL) {
        return TRUE;
    }
    len = mo_wcslen(name);
    if (len >= 4) {
        const WCHAR *ext = name + len - 4;
        if (mo_wcsicmp(ext, L".dll") == 0 || mo_wcsicmp(ext, L".exe") == 0 ||
            mo_wcsicmp(ext, L".sys") == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static LONG NTAPI hook_NtCreateSection(PHANDLE SectionHandle, ACCESS_MASK DesiredAccess,
                                       MO_OBJECT_ATTRIBUTES *ObjectAttributes,
                                       PLARGE_INTEGER MaximumSize, ULONG SectionPageProtection,
                                       ULONG AllocationAttributes, HANDLE FileHandle)
{
    MO_REWRITE_BEGIN()
    if (section_keeps_original(ObjectAttributes)) {
        useOa = ObjectAttributes;
    }
    LONG status = real_NtCreateSection(SectionHandle, DesiredAccess, useOa, MaximumSize,
                                       SectionPageProtection, AllocationAttributes, FileHandle);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_CREATE_SECTION, origName, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenSection(PHANDLE SectionHandle, ACCESS_MASK DesiredAccess,
                                     MO_OBJECT_ATTRIBUTES *ObjectAttributes)
{
    MO_REWRITE_BEGIN()
    if (section_keeps_original(ObjectAttributes)) {
        useOa = ObjectAttributes;
    }
    LONG status = real_NtOpenSection(SectionHandle, DesiredAccess, useOa);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_OPEN_SECTION, origName, status);
    }
    return status;
}

/* ---- Timers ---- */

static LONG NTAPI hook_NtCreateTimer(PHANDLE TimerHandle, ACCESS_MASK DesiredAccess,
                                     MO_OBJECT_ATTRIBUTES *ObjectAttributes, ULONG TimerType)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtCreateTimer(TimerHandle, DesiredAccess, useOa, TimerType);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_CREATE_TIMER, origName, status);
    }
    return status;
}

static LONG NTAPI hook_NtOpenTimer(PHANDLE TimerHandle, ACCESS_MASK DesiredAccess,
                                   MO_OBJECT_ATTRIBUTES *ObjectAttributes)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtOpenTimer(TimerHandle, DesiredAccess, useOa);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_OPEN_TIMER, origName, status);
    }
    return status;
}

/* ---- Named pipes ---- */

static LONG NTAPI hook_NtCreateNamedPipeFile(
    PHANDLE FileHandle, ULONG DesiredAccess, MO_OBJECT_ATTRIBUTES *ObjectAttributes,
    MO_IO_STATUS_BLOCK *IoStatusBlock, ULONG ShareAccess, ULONG CreateDisposition,
    ULONG CreateOptions, ULONG NamedPipeType, ULONG ReadMode, ULONG CompletionMode,
    ULONG MaximumInstances, ULONG InboundQuota, ULONG OutboundQuota,
    PLARGE_INTEGER DefaultTimeout)
{
    MO_REWRITE_BEGIN()
    LONG status = real_NtCreateNamedPipeFile(FileHandle, DesiredAccess, useOa, IoStatusBlock,
                                             ShareAccess, CreateDisposition, CreateOptions,
                                             NamedPipeType, ReadMode, CompletionMode,
                                             MaximumInstances, InboundQuota, OutboundQuota,
                                             DefaultTimeout);
    if (useOa != ObjectAttributes) {
        mo_diag_record(MO_HOOKID_NT_CREATE_NAMED_PIPE_FILE, origName, status);
    }
    return status;
}

BOOL mo_install_named_hooks(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return FALSE;
    }

    mo_hook_install((void **)&real_NtCreateMutant, (LPVOID)hook_NtCreateMutant, ntdll, "NtCreateMutant");
    mo_hook_install((void **)&real_NtOpenMutant, (LPVOID)hook_NtOpenMutant, ntdll, "NtOpenMutant");
    mo_hook_install((void **)&real_NtCreateEvent, (LPVOID)hook_NtCreateEvent, ntdll, "NtCreateEvent");
    mo_hook_install((void **)&real_NtOpenEvent, (LPVOID)hook_NtOpenEvent, ntdll, "NtOpenEvent");
    mo_hook_install((void **)&real_NtCreateSemaphore, (LPVOID)hook_NtCreateSemaphore, ntdll, "NtCreateSemaphore");
    mo_hook_install((void **)&real_NtOpenSemaphore, (LPVOID)hook_NtOpenSemaphore, ntdll, "NtOpenSemaphore");
    mo_hook_install((void **)&real_NtCreateSection, (LPVOID)hook_NtCreateSection, ntdll, "NtCreateSection");
    mo_hook_install((void **)&real_NtOpenSection, (LPVOID)hook_NtOpenSection, ntdll, "NtOpenSection");
    mo_hook_install((void **)&real_NtCreateTimer, (LPVOID)hook_NtCreateTimer, ntdll, "NtCreateTimer");
    mo_hook_install((void **)&real_NtOpenTimer, (LPVOID)hook_NtOpenTimer, ntdll, "NtOpenTimer");
    mo_hook_install((void **)&real_NtCreateNamedPipeFile, (LPVOID)hook_NtCreateNamedPipeFile,
                    ntdll, "NtCreateNamedPipeFile");
    return TRUE;
}
