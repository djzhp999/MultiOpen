/*
 * Inject32.exe - 32-bit relay used by the 64-bit host to inject payload32.dll
 * into an x86 target.
 *
 * Protocol (line based, written to stdout):
 *   PID=<pid>
 *   TID=<tid>
 *   STATUS=<0 on success, otherwise a failure code>
 *   READY                 (only on success; helper now waits for the host to
 *                          signal the named event)
 *   RESUMED               (target thread resumed)
 *
 * The target is created suspended, injected and left suspended until the host
 * has assigned it to the Job object and signals the event named by --event.
 * Environment variables (ProcessGroup, MultiOpenHooks, ...) are inherited from
 * the host-provided environment block.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define INJ_OK            0
#define INJ_BAD_ARGS      1
#define INJ_BAD_MACHINE   2
#define INJ_CREATE_FAILED 3
#define INJ_VMALLOC       4
#define INJ_WRITE         5
#define INJ_THREAD        6
#define INJ_TIMEOUT       7
#define INJ_LOADLIB_ZERO  8
#define INJ_NOT_LOADED    9
#define INJ_RESUME_TIMEOUT 12

static HANDLE g_out;

static void out_str(const char *s)
{
    DWORD written = 0;
    if (g_out != NULL && g_out != INVALID_HANDLE_VALUE) {
        WriteFile(g_out, s, (DWORD)strlen(s), &written, NULL);
    }
}

static void out_kv(const char *key, unsigned long value)
{
    char line[64];
    wsprintfA(line, "%s=%lu\r\n", key, value);
    out_str(line);
}

static BOOL pe_is_x86(const WCHAR *path, BOOL *isX86)
{
    HANDLE file;
    BYTE dos[64];
    DWORD got = 0;
    LONG e_lfanew;
    BYTE pehdr[6];

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    if (!ReadFile(file, dos, sizeof(dos), &got, NULL) || got < sizeof(dos) ||
        dos[0] != 'M' || dos[1] != 'Z') {
        CloseHandle(file);
        return FALSE;
    }
    e_lfanew = *(LONG *)(dos + 0x3C);
    if (e_lfanew <= 0 || e_lfanew > 1024 * 1024 ||
        SetFilePointer(file, e_lfanew, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
        !ReadFile(file, pehdr, sizeof(pehdr), &got, NULL) || got < sizeof(pehdr) ||
        pehdr[0] != 'P' || pehdr[1] != 'E') {
        CloseHandle(file);
        return FALSE;
    }
    *isX86 = (WORD)(pehdr[4] | (pehdr[5] << 8)) == IMAGE_FILE_MACHINE_I386;
    CloseHandle(file);
    return TRUE;
}

static BOOL module_loaded(DWORD pid, const WCHAR *dllPath)
{
    const WCHAR *base = dllPath;
    const WCHAR *p;
    HANDLE snap;
    MODULEENTRY32W me;
    BOOL found = FALSE;

    for (p = dllPath; *p; p++) {
        if (*p == L'\\' || *p == L'/') {
            base = p + 1;
        }
    }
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

static int inject(HANDLE process, DWORD pid, const WCHAR *dllPath, DWORD *winErr)
{
    SIZE_T bytes = (wcslen(dllPath) + 1) * sizeof(WCHAR);
    LPVOID remote;
    HANDLE thread;
    DWORD wait;
    DWORD exitCode = 0;
    HMODULE kernel32;
    FARPROC loadLibrary;

    *winErr = 0;
    remote = VirtualAllocEx(process, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        *winErr = GetLastError();
        return INJ_VMALLOC;
    }
    if (!WriteProcessMemory(process, remote, dllPath, bytes, NULL)) {
        *winErr = GetLastError();
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return INJ_WRITE;
    }
    kernel32 = GetModuleHandleW(L"kernel32.dll");
    loadLibrary = kernel32 ? GetProcAddress(kernel32, "LoadLibraryW") : NULL;
    if (!loadLibrary) {
        *winErr = ERROR_PROC_NOT_FOUND;
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return INJ_THREAD;
    }
    thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)loadLibrary, remote, 0, NULL);
    if (!thread) {
        *winErr = GetLastError();
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return INJ_THREAD;
    }
    wait = WaitForSingleObject(thread, 15000);
    if (wait != WAIT_TIMEOUT) {
        GetExitCodeThread(thread, &exitCode);
    }
    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    if (wait == WAIT_TIMEOUT) {
        return INJ_TIMEOUT;
    }
    for (int i = 0; i < 50; i++) {
        if (module_loaded(pid, dllPath)) {
            return INJ_OK;
        }
        Sleep(40);
    }
    if (exitCode == 0) {
        *winErr = ERROR_MOD_NOT_FOUND;
        return INJ_LOADLIB_ZERO;
    }
    return INJ_NOT_LOADED;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE prev, LPSTR cmdLineA, int showCmd)
{
    int argc = 0;
    LPWSTR *argv;
    const WCHAR *exe = NULL, *dir = NULL, *dll = NULL, *eventName = NULL;
    WCHAR cmd[4096];
    WCHAR args[2048] = L"";
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    BOOL isX86 = FALSE;
    DWORD winErr = 0;
    int inj;
    DWORD envLen;

    (void)instance;
    (void)prev;
    (void)cmdLineA;
    (void)showCmd;

    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        out_kv("STATUS", INJ_BAD_ARGS);
        return 1;
    }
    for (int i = 1; i + 1 < argc; i++) {
        if (wcscmp(argv[i], L"--exe") == 0) {
            exe = argv[++i];
        } else if (wcscmp(argv[i], L"--dir") == 0) {
            dir = argv[++i];
        } else if (wcscmp(argv[i], L"--dll") == 0) {
            dll = argv[++i];
        } else if (wcscmp(argv[i], L"--event") == 0) {
            eventName = argv[++i];
        }
    }
    if (!exe || !dir || !dll || !eventName) {
        out_kv("STATUS", INJ_BAD_ARGS);
        return 1;
    }

    envLen = GetEnvironmentVariableW(L"MultiOpenInjectArgs", args, 2048);
    if (envLen >= 2048) {
        args[0] = 0;
    }

    if (!pe_is_x86(exe, &isX86) || !isX86) {
        out_kv("STATUS", INJ_BAD_MACHINE);
        return 1;
    }

    swprintf(cmd, 4096, L"\"%ls\"%ls%ls", exe, args[0] ? L" " : L"", args);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    /*
     * The helper's own stdout is the protocol pipe. Standard handles are
     * propagated to child processes even with bInheritHandles=FALSE, which
     * would make the target hold the pipe open until it exits. Explicitly give
     * the target no standard handles so the host sees EOF as soon as the helper
     * exits.
     */
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = NULL;
    si.hStdOutput = NULL;
    si.hStdError = NULL;
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE,
                        CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, NULL, dir, &si, &pi)) {
        winErr = GetLastError();
        out_kv("WINERR", winErr);
        out_kv("STATUS", INJ_CREATE_FAILED);
        return 1;
    }

    inj = inject(pi.hProcess, pi.dwProcessId, dll, &winErr);
    if (inj != INJ_OK) {
        TerminateProcess(pi.hProcess, 1);
        out_kv("WINERR", winErr);
        out_kv("STATUS", (unsigned long)inj);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 1;
    }

    out_kv("PID", pi.dwProcessId);
    out_kv("TID", pi.dwThreadId);
    out_kv("STATUS", INJ_OK);
    out_str("READY\r\n");

    {
        HANDLE go = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, eventName);
        DWORD wait = go ? WaitForSingleObject(go, 20000) : WAIT_FAILED;
        if (go) {
            CloseHandle(go);
        }
        if (wait != WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess, 1);
            out_kv("STATUS", INJ_RESUME_TIMEOUT);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return 1;
        }
    }

    ResumeThread(pi.hThread);
    out_str("RESUMED\r\n");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    LocalFree(argv);
    return 0;
}
