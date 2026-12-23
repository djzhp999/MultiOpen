/*
 * DLL injection (same-bitness target) and the 32-bit relay host side.
 */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>

#define MO_INJ_OK            0
#define MO_INJ_VMALLOC       1
#define MO_INJ_WRITE         2
#define MO_INJ_THREAD        3
#define MO_INJ_TIMEOUT       4
#define MO_INJ_LOADLIB_ZERO  5
#define MO_INJ_NOT_LOADED    6
#define MO_INJ_PROCESS       7

static LPVOID remote_load_library(HANDLE process, DWORD pid, const WCHAR *dllPath,
                                  BOOL *timedOut, DWORD *winErr)
{
    SIZE_T bytes;
    LPVOID remote;
    HANDLE thread;
    DWORD wait;
    DWORD exitCode = 0;
    FARPROC loadLibrary;
    HMODULE kernel32;
    LPVOID module = NULL;

    *timedOut = FALSE;
    *winErr = 0;
    bytes = (wcslen(dllPath) + 1) * sizeof(WCHAR);
    remote = VirtualAllocEx(process, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        *winErr = GetLastError();
        return NULL;
    }
    if (!WriteProcessMemory(process, remote, dllPath, bytes, NULL)) {
        *winErr = GetLastError();
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return NULL;
    }
    kernel32 = GetModuleHandleW(L"kernel32.dll");
    loadLibrary = kernel32 ? GetProcAddress(kernel32, "LoadLibraryW") : NULL;
    if (!loadLibrary) {
        *winErr = ERROR_PROC_NOT_FOUND;
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return NULL;
    }
    thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)loadLibrary, remote, 0, NULL);
    if (!thread) {
        *winErr = GetLastError();
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return NULL;
    }
    wait = WaitForSingleObject(thread, 15000);
    if (wait == WAIT_TIMEOUT) {
        *timedOut = TRUE;
    } else {
        GetExitCodeThread(thread, &exitCode);
    }
    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);

    /* Verify through the module list rather than trusting the truncated
     * HMODULE returned by the remote thread. */
    for (int i = 0; i < 50; i++) {
        if (process_module_loaded(pid, dllPath)) {
            module = (LPVOID)(ULONG_PTR)1;
            break;
        }
        Sleep(40);
    }
    if (!module && !*timedOut && *winErr == 0) {
        *winErr = (exitCode == 0) ? ERROR_MOD_NOT_FOUND : ERROR_DLL_INIT_FAILED;
    }
    return module;
}

DWORD inject_dll_into_process(HANDLE process, DWORD pid, const WCHAR *dllPath, DWORD *winErr)
{
    BOOL timedOut = FALSE;
    DWORD err = 0;
    LPVOID module;

    if (winErr) {
        *winErr = 0;
    }
    module = remote_load_library(process, pid, dllPath, &timedOut, &err);
    if (module) {
        return MO_INJ_OK;
    }
    if (winErr) {
        *winErr = err;
    }
    if (timedOut) {
        return MO_INJ_TIMEOUT;
    }
    if (err == ERROR_MOD_NOT_FOUND) {
        return MO_INJ_NOT_LOADED;
    }
    return MO_INJ_THREAD;
}

/* ---- 32-bit relay ---- */

static BOOL pipe_wait_marker(HANDLE pipe, char *buf, size_t cap, size_t *len,
                             const char *marker, DWORD timeoutMs)
{
    DWORD start = GetTickCount();
    for (;;) {
        DWORD avail = 0;
        if (marker && strstr(buf, marker)) {
            return TRUE;
        }
        if (!PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL)) {
            /* Pipe closed: drain whatever is left. */
            DWORD got = 0;
            if (*len + 1 < cap && ReadFile(pipe, buf + *len, (DWORD)(cap - 1 - *len), &got, NULL)) {
                *len += got;
                buf[*len] = 0;
            }
            return marker ? (strstr(buf, marker) != NULL) : TRUE;
        }
        if (avail > 0) {
            DWORD got = 0;
            DWORD want = (DWORD)(cap - 1 - *len);
            if (want == 0) {
                return FALSE;
            }
            if (want > avail) {
                want = avail;
            }
            if (!ReadFile(pipe, buf + *len, want, &got, NULL) || got == 0) {
                return marker ? (strstr(buf, marker) != NULL) : TRUE;
            }
            *len += got;
            buf[*len] = 0;
            continue;
        }
        if (GetTickCount() - start > timeoutMs) {
            return FALSE;
        }
        Sleep(20);
    }
}

static BOOL pipe_drain(HANDLE pipe, char *buf, size_t cap, size_t *len, DWORD timeoutMs)
{
    DWORD start = GetTickCount();
    for (;;) {
        DWORD avail = 0;
        DWORD got = 0;
        if (!PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL)) {
            return TRUE; /* broken pipe = EOF */
        }
        if (avail > 0) {
            DWORD want = (DWORD)(cap - 1 - *len);
            if (want > avail) {
                want = avail;
            }
            if (want > 0 && ReadFile(pipe, buf + *len, want, &got, NULL) && got > 0) {
                *len += got;
                buf[*len] = 0;
            }
            continue;
        }
        if (GetTickCount() - start > timeoutMs) {
            return FALSE;
        }
        Sleep(20);
    }
}

static BOOL parse_kv(const char *buf, const char *key, DWORD *out)
{
    const char *p = strstr(buf, key);
    if (!p) {
        return FALSE;
    }
    p += strlen(key);
    *out = (DWORD)strtoul(p, NULL, 10);
    return TRUE;
}

static void quote_arg(WCHAR *out, size_t outChars, const WCHAR *arg)
{
    size_t pos = 0;
    if (outChars == 0) {
        return;
    }
    if (pos + 1 < outChars) {
        out[pos++] = L'"';
    }
    for (; arg && *arg && pos + 2 < outChars; arg++) {
        out[pos++] = *arg;
    }
    if (pos + 1 < outChars) {
        out[pos++] = L'"';
    }
    out[pos] = 0;
}

BOOL run_inject32(HANDLE job, const WCHAR *helperPath, const WCHAR *exePath,
                  const WCHAR *workDir, const WCHAR *payload32, WCHAR *envBlock,
                  DWORD *outPid, WCHAR *errText, size_t errChars, MoLogFn log, void *ctx)
{
    static LONG counter = 0;
    WCHAR eventName[96];
    WCHAR cmd[3072];
    WCHAR qHelper[1100], qExe[1100], qDir[1100], qDll[1100], qEvent[256];
    SECURITY_ATTRIBUTES sa;
    HANDLE rd = NULL, wr = NULL;
    HANDLE goEvent = NULL;
    PROCESS_INFORMATION pi;
    STARTUPINFOW si;
    char out[2048];
    size_t outLen = 0;
    DWORD pid = 0, status = 0xFFFFFFFFu, helperStatus = 0;
    BOOL ok = FALSE;
    LONG id = InterlockedIncrement(&counter);

    if (outPid) {
        *outPid = 0;
    }
    if (errText && errChars) {
        errText[0] = 0;
    }
    wcscpy(eventName, L"Local\\MultiOpenGo_");
    {
        WCHAR num[32];
        mo_swprintf(num, 32, L"%lu_%ld", GetCurrentProcessId(), id);
        wcscat(eventName, num);
    }
    goEvent = CreateEventW(NULL, TRUE, FALSE, eventName);
    if (!goEvent) {
        mo_swprintf(errText, errChars, L"E1009 创建同步事件失败 (错误 %lu)", GetLastError());
        return FALSE;
    }

    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        mo_swprintf(errText, errChars, L"E1009 创建管道失败 (错误 %lu)", GetLastError());
        CloseHandle(goEvent);
        return FALSE;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    quote_arg(qHelper, 1100, helperPath);
    quote_arg(qExe, 1100, exePath);
    quote_arg(qDir, 1100, workDir);
    quote_arg(qDll, 1100, payload32);
    quote_arg(qEvent, 256, eventName);
    mo_swprintf(cmd, 3072, L"%ls --exe %ls --dir %ls --dll %ls --event %ls",
             qHelper, qExe, qDir, qDll, qEvent);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (si.hStdInput == INVALID_HANDLE_VALUE) {
        si.hStdInput = NULL;
    }
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(helperPath, cmd, NULL, NULL, TRUE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, envBlock, workDir,
                        &si, &pi)) {
        mo_swprintf(errText, errChars, L"E1009 无法启动 32 位辅助进程 (错误 %lu)", GetLastError());
        CloseHandle(rd);
        CloseHandle(wr);
        CloseHandle(goEvent);
        return FALSE;
    }
    CloseHandle(wr);
    wr = NULL;

    {
        DWORD tStart = GetTickCount();
        DWORD tResume;
        out[0] = 0;
        if (!pipe_wait_marker(rd, out, sizeof(out), &outLen, "READY", 20000)) {
            pipe_drain(rd, out, sizeof(out), &outLen, 500);
            if (parse_kv(out, "STATUS=", &status) && status != 0) {
                mo_swprintf(errText, errChars, L"E1009 32 位注入失败 (helper status=%lu)", status);
            } else {
                mo_swprintf(errText, errChars, L"E1009 32 位辅助进程未就绪");
            }
            goto cleanup;
        }
        mo_log(log, ctx, L"[helper] READY 用时 %lu ms", GetTickCount() - tStart);
        if (!parse_kv(out, "PID=", &pid) || pid == 0) {
            mo_swprintf(errText, errChars, L"E1009 辅助进程未返回 PID");
            goto cleanup;
        }

        if (job) {
            HANDLE target = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
                                        FALSE, pid);
            if (target) {
                if (!AssignProcessToJobObject(job, target)) {
                    mo_log(log, ctx, L"[警告] 未能把 PID %lu 绑定到 Job 对象 (错误 %lu)", pid, GetLastError());
                }
                CloseHandle(target);
            }
        }

        tResume = GetTickCount();
        SetEvent(goEvent);
        WaitForSingleObject(pi.hProcess, 15000);
        GetExitCodeProcess(pi.hProcess, &helperStatus);
        mo_log(log, ctx, L"[helper] 等待退出 用时 %lu ms exit=%lu", GetTickCount() - tResume, helperStatus);
        pipe_drain(rd, out, sizeof(out), &outLen, 3000);
        mo_log(log, ctx, L"[helper] drain 用时 %lu ms", GetTickCount() - tResume);
    }
    if (strstr(out, "RESUMED") == NULL) {
        mo_swprintf(errText, errChars, L"E1009 32 位辅助进程未恢复目标线程 (helper exit=%lu)", helperStatus);
        goto cleanup;
    }

    if (outPid) {
        *outPid = pid;
    }
    ok = TRUE;

cleanup:
    if (!ok && pid) {
        HANDLE target = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (target) {
            TerminateProcess(target, 1);
            CloseHandle(target);
        }
    }
    if (rd) {
        CloseHandle(rd);
    }
    if (pi.hThread) {
        CloseHandle(pi.hThread);
    }
    if (pi.hProcess) {
        CloseHandle(pi.hProcess);
    }
    CloseHandle(goEvent);
    return ok;
}
