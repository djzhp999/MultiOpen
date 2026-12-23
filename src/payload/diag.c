/*
 * Shared-memory diagnostics ring.
 *
 * Normally the host creates the mapping ("MultiOpenDiag_<hostpid>_<index>"),
 * initializes its header and passes the name in MultiOpenDiagMap. The payload
 * opens that mapping and writes records into it. If the host-provided mapping
 * cannot be opened, the payload falls back to creating a mapping itself named
 * "MultiOpenDiag_<pid>".
 *
 * Records are written lock-free: a slot is reserved with InterlockedIncrement
 * on the header's write index, filled, and committed by publishing the matching
 * sequence number in Record->Commit. Readers must check Commit.
 */
#include "payload.h"

typedef struct _MO_DIAG_BREADCRUMB {
    DWORD Stage;
    DWORD WinError;
    WCHAR MapName[64];
} MO_DIAG_BREADCRUMB;

/*
 * Tiny binary breadcrumb under %LOCALAPPDATA%\MultiOpen (or %TEMP%) used only
 * while diagnostics are enabled: records the last init stage so the host can
 * explain a missing mapping.
 */
static void diag_breadcrumb(DWORD stage, DWORD err)
{
    WCHAR dir[512];
    WCHAR path[700];
    WCHAR num[16];
    HANDLE file;

    if (GetEnvironmentVariableW(L"LOCALAPPDATA", dir, 512) == 0) {
        if (GetEnvironmentVariableW(L"TEMP", dir, 512) == 0) {
            return;
        }
    }
    mo_strcpy(path, dir, 700);
    mo_strcat(path, L"\\MultiOpen\\diag_fail_", 700);
    mo_format_u32(GetCurrentProcessId(), num, 16);
    mo_strcat(path, num, 700);
    mo_strcat(path, L".txt", 700);

    file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    {
        MO_DIAG_BREADCRUMB bc;
        DWORD written = 0;
        bc.Stage = stage;
        bc.WinError = err;
        mo_strcpy(bc.MapName, g_mo.diagMapName, 64);
        WriteFile(file, &bc, sizeof(bc), &written, NULL);
    }
    CloseHandle(file);
}

void mo_diag_init(void)
{
    WCHAR name[64];
    HANDLE mapping;
    PVOID view = NULL;
    MO_DIAG_HEADER *hdr;
    BOOL hostProvided;

    if (!g_mo.diagEnabled) {
        if (g_mo.diagEnvSeen) {
            diag_breadcrumb(0, 0); /* env present but value was not "1" */
        }
        return;
    }

    mo_strcpy(name, g_mo.diagMapName, 64);
    hostProvided = (name[0] != 0);
    if (!hostProvided) {
        WCHAR num[16];
        mo_strcpy(name, MO_DIAG_MAP_PREFIX, 64);
        mo_format_u32(GetCurrentProcessId(), num, 16);
        mo_strcat(name, num, 64);
        mo_strcpy(g_mo.diagMapName, name, 64);
    }
    diag_breadcrumb(11, 0);

    if (hostProvided) {
        mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
        if (mapping) {
            view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, MO_DIAG_MAP_SIZE);
            if (!view) {
                diag_breadcrumb(2, GetLastError());
            }
            CloseHandle(mapping);
            if (view) {
                g_mo.diagView = view;
                diag_breadcrumb(20, 0);
                return;
            }
        } else {
            diag_breadcrumb(4, GetLastError());
        }
    }

    /* Fallback (or no host mapping): create the mapping ourselves. */
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                 MO_DIAG_MAP_SIZE, name);
    if (!mapping) {
        diag_breadcrumb(1, GetLastError());
        return;
    }
    diag_breadcrumb(12, 0);
    view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, MO_DIAG_MAP_SIZE);
    if (!view) {
        diag_breadcrumb(2, GetLastError());
    }
    CloseHandle(mapping);
    if (!view) {
        return;
    }

    memset(view, 0, MO_DIAG_MAP_SIZE);
    hdr = (MO_DIAG_HEADER *)view;
    hdr->Magic = MO_DIAG_MAGIC;
    hdr->Version = MO_DIAG_VERSION;
    g_mo.diagView = view;
    diag_breadcrumb(13, 0);
}

void mo_diag_record(ULONG hookId, const WCHAR *name, LONG status)
{
    MO_DIAG_HEADER *hdr = (MO_DIAG_HEADER *)g_mo.diagView;
    MO_DIAG_RECORD *rec;
    FILETIME ft;
    ULONG idx;
    size_t i;

    if (!hdr || hdr->Magic != MO_DIAG_MAGIC) {
        return;
    }

    idx = (ULONG)InterlockedIncrement(&hdr->WriteIndex) - 1;
    rec = (MO_DIAG_RECORD *)((BYTE *)hdr + MO_DIAG_HEADER_SIZE) + (idx % MO_DIAG_SLOTS);

    GetSystemTimeAsFileTime(&ft);
    rec->TimestampLow = ft.dwLowDateTime;
    rec->TimestampHigh = ft.dwHighDateTime;
    rec->ProcessId = GetCurrentProcessId();
    rec->ThreadId = GetCurrentThreadId();
    rec->HookId = hookId;
    rec->Status = status;

    if (name) {
        for (i = 0; i + 1 < MO_DIAG_NAME_CHARS && name[i]; i++) {
            rec->Name[i] = name[i];
        }
    } else {
        i = 0;
    }
    rec->Name[i] = 0;

    InterlockedExchange((volatile LONG *)&rec->Commit, (LONG)(idx + 1));
}
