/*
 * SingleInstanceDemo - test target for MultiOpen.
 *
 * It mimics the three common single-instance mechanisms:
 *   --mutex <name>        named mutex
 *   --lockfile <path>     exclusively opened lock file
 *   --window              FindWindow on its own window class/title
 *   --run <ms>            how long to stay alive (default 4000)
 *
 * Exit code 3 means "another instance detected"; 0 means it ran normally.
 */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdarg.h>

static FILE *g_log;

static void dlog(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fputs(buf, stdout);
    fflush(stdout);
    if (g_log) {
        fputs(buf, g_log);
        fflush(g_log);
    }
}

static LRESULT CALLBACK demo_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)wp;
    (void)lp;
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    while ((int)(GetTickCount() - end) < 0) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(20);
    }
}

int wmain(int argc, wchar_t **argv)
{
    const wchar_t *mutexName = NULL;
    const wchar_t *lockPath = NULL;
    const wchar_t *logPath = NULL;
    int useWindow = 0;
    int regCheck = 0;
    int spawnChild = 0;
    int pipeCheck = 0;
    DWORD runMs = 4000;
    HANDLE mutex = NULL;
    HANDLE lockFile = NULL;
    HANDLE stopEvent = NULL;
    HWND hwnd = NULL;

    SetConsoleOutputCP(CP_UTF8);
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--mutex") == 0 && i + 1 < argc) {
            mutexName = argv[++i];
        } else if (wcscmp(argv[i], L"--lockfile") == 0 && i + 1 < argc) {
            lockPath = argv[++i];
        } else if (wcscmp(argv[i], L"--window") == 0) {
            useWindow = 1;
        } else if (wcscmp(argv[i], L"--regcheck") == 0) {
            regCheck = 1;
        } else if (wcscmp(argv[i], L"--spawn-child") == 0) {
            spawnChild = 1;
        } else if (wcscmp(argv[i], L"--pipecheck") == 0) {
            pipeCheck = 1;
        } else if (wcscmp(argv[i], L"--run") == 0 && i + 1 < argc) {
            runMs = (DWORD)wcstoul(argv[++i], NULL, 10);
        } else if (wcscmp(argv[i], L"--logfile") == 0 && i + 1 < argc) {
            logPath = argv[++i];
        }
    }
    if (logPath) {
        g_log = _wfopen(logPath, L"a");
    }

    if (mutexName) {
        mutex = CreateMutexW(NULL, TRUE, mutexName);
        if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            dlog("ALREADY_RUNNING mutex=%S\n", mutexName);
            return 3;
        }
    }

    if (lockPath) {
        lockFile = CreateFileW(lockPath, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (lockFile == INVALID_HANDLE_VALUE) {
            dlog("ALREADY_RUNNING lockfile=%S\n", lockPath);
            if (mutex) {
                CloseHandle(mutex);
            }
            return 3;
        }
    }

    if (useWindow) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = demo_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = L"MultiOpenDemoClass";
        RegisterClassExW(&wc);
        if (FindWindowW(L"MultiOpenDemoClass", L"MultiOpenDemo")) {
            dlog("ALREADY_RUNNING window\n");
            if (lockFile) CloseHandle(lockFile);
            if (mutex) CloseHandle(mutex);
            return 3;
        }
        hwnd = CreateWindowExW(0, L"MultiOpenDemoClass", L"MultiOpenDemo",
                               WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 320, 200,
                               NULL, NULL, wc.hInstance, NULL);
        if (hwnd) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        }
    }

    if (regCheck) {
        HKEY key = NULL;
        LONG rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                                0, KEY_READ, &key);
        if (rc == ERROR_SUCCESS && key) {
            WCHAR product[96];
            DWORD cb = sizeof(product);
            DWORD type = 0;
            LONG qrc = RegQueryValueExW(key, L"ProductName", NULL, &type, (LPBYTE)product, &cb);
            dlog("REGCHECK ok product=%S\n", qrc == ERROR_SUCCESS ? product : L"?");
            RegCloseKey(key);
        } else {
            dlog("REGCHECK fail rc=%ld\n", rc);
        }
    }

    dlog("STARTED pid=%lu\n", GetCurrentProcessId());

    if (pipeCheck) {
        const WCHAR *pipeName = L"\\\\.\\pipe\\MultiOpenSmokePipe";
        HANDLE server = CreateNamedPipeW(pipeName, PIPE_ACCESS_DUPLEX,
                                         PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_READMODE_BYTE,
                                         1, 256, 256, 0, NULL);
        if (server != INVALID_HANDLE_VALUE) {
            HANDLE client = CreateFileW(pipeName, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                                        OPEN_EXISTING, 0, NULL);
            if (client != INVALID_HANDLE_VALUE) {
                dlog("PIPECHECK ok\n");
                CloseHandle(client);
            } else {
                dlog("PIPECHECK fail err=%lu\n", GetLastError());
            }
            CloseHandle(server);
        } else {
            dlog("PIPECHECK serverfail err=%lu\n", GetLastError());
        }
    }

    if (spawnChild && mutexName) {
        WCHAR self_path[1024];
        WCHAR cmd[2048];
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        DWORD exitCode = 0;

        if (GetModuleFileNameW(NULL, self_path, 1024) > 0) {
            swprintf(cmd, 2048, L"\"%ls\" --mutex %ls --run 600 --logfile \"%ls\"",
                     self_path, mutexName, logPath ? logPath : L"");
            memset(&si, 0, sizeof(si));
            si.cb = sizeof(si);
            memset(&pi, 0, sizeof(pi));
            if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                WaitForSingleObject(pi.hProcess, 10000);
                GetExitCodeProcess(pi.hProcess, &exitCode);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                dlog("CHILD_EXIT=%lu\n", exitCode);
            } else {
                dlog("CHILD_SPAWN_FAILED err=%lu\n", GetLastError());
            }
        }
    }

    if (useWindow) {
        pump(runMs);
    } else {
        stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (stopEvent) {
            WaitForSingleObject(stopEvent, runMs);
            CloseHandle(stopEvent);
        } else {
            Sleep(runMs);
        }
    }

    dlog("EXITING pid=%lu\n", GetCurrentProcessId());
    if (hwnd) {
        DestroyWindow(hwnd);
    }
    if (lockFile) {
        CloseHandle(lockFile);
    }
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    if (g_log) {
        fclose(g_log);
    }
    return 0;
}
