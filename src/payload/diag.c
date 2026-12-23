/*
 * Shared-memory diagnostics ring.
 *
 * The host creates no mapping; the payload creates "Local\\MultiOpenDiag_<pid>"
 * on demand when MultiOpenDiag=1. Records are written lock-free: a slot is
 * reserved with InterlockedIncrement on the header's write index, filled, and
 * committed by publishing the matching sequence number in Record->Commit.
 * Readers may therefore see incomplete slots and must check Commit.
 */
#include "payload.h"

void mo_diag_init(void)
{
    WCHAR name[64];
    HANDLE mapping;
    PVOID view;
    MO_DIAG_HEADER *hdr;
    DWORD pid;

    if (!g_mo.diagEnabled) {
        return;
    }

    pid = GetCurrentProcessId();
    mo_strcpy(name, MO_DIAG_MAP_PREFIX, 64);
    {
        WCHAR num[16];
        mo_format_u32(pid, num, 16);
        mo_strcat(name, num, 64);
    }
    mo_strcpy(g_mo.diagMapName, name, 64);

    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                 MO_DIAG_MAP_SIZE, name);
    if (!mapping) {
        return;
    }
    view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, MO_DIAG_MAP_SIZE);
    CloseHandle(mapping);
    if (!view) {
        return;
    }

    memset(view, 0, MO_DIAG_MAP_SIZE);
    hdr = (MO_DIAG_HEADER *)view;
    hdr->Magic = MO_DIAG_MAGIC;
    hdr->Version = MO_DIAG_VERSION;
    g_mo.diagView = view;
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
