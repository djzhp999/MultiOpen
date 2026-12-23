/*
 * Process/module enumeration and PE machine detection.
 */
#include "app.h"
#include <tlhelp32.h>

int find_processes_by_name(const WCHAR *exePath, DWORD *pids, int maxPids)
{
    HANDLE snap;
    PROCESSENTRY32W pe;
    const WCHAR *base = mo_path_basename(exePath);
    DWORD self = GetCurrentProcessId();
    int found = 0;
    BOOL ok;

    if (!exePath || !exePath[0]) {
        return 0;
    }
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }
    pe.dwSize = sizeof(pe);
    ok = Process32FirstW(snap, &pe);
    while (ok) {
        if (pe.th32ProcessID != 0 && pe.th32ProcessID != self &&
            _wcsicmp(pe.szExeFile, base) == 0) {
            if (pids && found < maxPids) {
                pids[found] = pe.th32ProcessID;
            }
            found++;
        }
        ok = Process32NextW(snap, &pe);
    }
    CloseHandle(snap);
    return found;
}

BOOL process_module_loaded(DWORD pid, const WCHAR *dllPath)
{
    HANDLE snap;
    MODULEENTRY32W me;
    const WCHAR *base = mo_path_basename(dllPath);
    BOOL found = FALSE;

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, base) == 0) {
                found = TRUE;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

BOOL pe_machine(const WCHAR *path, WORD *machine)
{
    HANDLE file;
    BYTE dos[64];
    DWORD got = 0;
    LONG e_lfanew;
    BYTE pehdr[6];

    if (!path || !machine) {
        return FALSE;
    }
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    if (!ReadFile(file, dos, sizeof(dos), &got, NULL) || got < sizeof(dos) ||
        dos[0] != 'M' || dos[1] != 'Z') {
        CloseHandle(file);
        return FALSE;
    }
    e_lfanew = *(LONG *)(dos + 0x3C);
    if (e_lfanew <= 0 || e_lfanew > 1024 * 1024) {
        CloseHandle(file);
        return FALSE;
    }
    if (SetFilePointer(file, e_lfanew, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) {
        CloseHandle(file);
        return FALSE;
    }
    if (!ReadFile(file, pehdr, sizeof(pehdr), &got, NULL) || got < sizeof(pehdr) ||
        pehdr[0] != 'P' || pehdr[1] != 'E' || pehdr[2] != 0 || pehdr[3] != 0) {
        CloseHandle(file);
        return FALSE;
    }
    *machine = (WORD)(pehdr[4] | (pehdr[5] << 8));
    CloseHandle(file);
    return *machine == IMAGE_FILE_MACHINE_I386 || *machine == IMAGE_FILE_MACHINE_AMD64;
}
