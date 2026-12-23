/*
 * Child-process propagation.
 *
 * The payload renames named objects to "name_G<group>". Processes that the
 * target starts itself (renderers, crash handlers, helpers) are not launched
 * by our host, so they would keep using the original names and could no longer
 * talk to their parent (symptom: UI stuck on a loading spinner). To keep the
 * whole process tree in the same namespace we intercept CreateProcessW/A in
 * kernelbase, force the child to start suspended, load this same payload DLL
 * into it (the child inherits ProcessGroup and the other environment
 * variables) and then resume it as the caller expected.
 */
#include "payload.h"

typedef BOOL (WINAPI *PFN_CreateProcessW)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES,
                                          LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID,
                                          LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);
typedef BOOL (WINAPI *PFN_CreateProcessA)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES,
                                          LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID,
                                          LPCWSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION);

static PFN_CreateProcessW real_CreateProcessW;
static PFN_CreateProcessA real_CreateProcessA;

#define MO_CREATE_PROTECTED_PROCESS 0x40000000u
#define MO_CP_SKIP_INJECT (DEBUG_PROCESS | DEBUG_ONLY_THIS_PROCESS | MO_CREATE_PROTECTED_PROCESS)

/* Result codes recorded in diagnostics (Status field). */
#define MO_CHILD_INJECT_OK     0u
#define MO_CHILD_SKIP_ARCH     1u
#define MO_CHILD_SKIP_FLAGS    2u
#define MO_CHILD_FAILED        3u
#define MO_CHILD_NO_SELF_PATH  4u
#define MO_CHILD_CREATE_FAILED 5u

static DWORD inject_into_child(HANDLE process, DWORD pid)
{
    SIZE_T bytes;
    LPVOID remote;
    FARPROC loadLibrary;
    HANDLE thread;

    if (!g_mo.selfPath[0] || !process) {
        return MO_CHILD_NO_SELF_PATH;
    }
#ifdef _WIN64
    {
        BOOL wow = FALSE;
        if (IsWow64Process(process, &wow) && wow) {
            return MO_CHILD_SKIP_ARCH; /* 32-bit child: x64 payload cannot load there */
        }
    }
#endif
    bytes = (mo_wcslen(g_mo.selfPath) + 1) * sizeof(WCHAR);
    remote = VirtualAllocEx(process, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        return MO_CHILD_FAILED;
    }
    if (!WriteProcessMemory(process, remote, g_mo.selfPath, bytes, NULL)) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return MO_CHILD_FAILED;
    }
    loadLibrary = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    if (!loadLibrary) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return MO_CHILD_FAILED;
    }
    thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)loadLibrary,
                                remote, 0, NULL);
    if (!thread) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return MO_CHILD_FAILED;
    }
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    mo_note_child_pid(pid);
    return MO_CHILD_INJECT_OK;
}

static void diag_record_create(ULONG hookId, BOOL isWide, LPCWSTR appW, LPCWSTR cmdW,
                               LPCSTR appA, LPCSTR cmdA, DWORD result)
{
    if (isWide) {
        const WCHAR *name = cmdW ? cmdW : (appW ? appW : L"");
        mo_diag_record(hookId, name, (LONG)result);
    } else {
        const char *s = cmdA ? cmdA : (appA ? appA : "");
        WCHAR w[MO_DIAG_NAME_CHARS];
        w[0] = 0;
        MultiByteToWideChar(CP_ACP, 0, s, -1, w, MO_DIAG_NAME_CHARS);
        w[MO_DIAG_NAME_CHARS - 1] = 0;
        mo_diag_record(hookId, w, (LONG)result);
    }
}

static BOOL create_process_common(ULONG hookId, BOOL isWide, void *realFn,
                                  LPCWSTR appW, LPWSTR cmdW, LPCSTR appA, LPSTR cmdA,
                                  LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
                                  BOOL inherit, DWORD flags, LPVOID env, LPCWSTR cwd,
                                  void *si, LPPROCESS_INFORMATION pi)
{
    BOOL skip = (flags & MO_CP_SKIP_INJECT) != 0;
    BOOL addedSuspended = FALSE;
    DWORD flags2 = flags;
    LPVOID env2 = NULL;
    BOOL ok;

    if (!skip && (flags & CREATE_SUSPENDED) == 0) {
        flags2 |= CREATE_SUSPENDED;
        addedSuspended = TRUE;
    }
    if (!skip && isWide && env != NULL) {
        /* CreateProcessA may receive an ANSI environment block; only the wide
         * API has a layout we can safely parse and merge. */
        env2 = mo_env_with_overrides(env);
    }

    if (isWide) {
        ok = ((PFN_CreateProcessW)realFn)(appW, cmdW, pa, ta, inherit, flags2,
                                          env2 ? env2 : env, cwd, (LPSTARTUPINFOW)si, pi);
    } else {
        ok = ((PFN_CreateProcessA)realFn)(appA, cmdA, pa, ta, inherit, flags2,
                                          env2 ? env2 : env, cwd, (LPSTARTUPINFOA)si, pi);
    }
    if (env2) {
        HeapFree(GetProcessHeap(), 0, env2);
    }
    if (ok) {
        DWORD inj = skip ? MO_CHILD_SKIP_FLAGS : inject_into_child(pi->hProcess, pi->dwProcessId);
        if (addedSuspended) {
            ResumeThread(pi->hThread);
        }
        diag_record_create(hookId, isWide, appW, cmdW, appA, cmdA, inj);
    } else {
        diag_record_create(hookId, isWide, appW, cmdW, appA, cmdA, MO_CHILD_CREATE_FAILED);
    }
    return ok;
}

static BOOL WINAPI hook_CreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa,
                                       LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags,
                                       LPVOID env, LPCWSTR cwd, LPSTARTUPINFOW si,
                                       LPPROCESS_INFORMATION pi)
{
    return create_process_common(MO_HOOKID_CREATE_PROCESS_W, TRUE, (void *)real_CreateProcessW,
                                 app, cmd, NULL, NULL,
                                 pa, ta, inherit, flags, env, cwd, si, pi);
}

static BOOL WINAPI hook_CreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa,
                                       LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags,
                                       LPVOID env, LPCWSTR cwd, LPSTARTUPINFOA si,
                                       LPPROCESS_INFORMATION pi)
{
    return create_process_common(MO_HOOKID_CREATE_PROCESS_A, FALSE, (void *)real_CreateProcessA,
                                 NULL, NULL, app, cmd,
                                 pa, ta, inherit, flags, env, cwd, si, pi);
}

BOOL mo_install_create_hooks(void)
{
    HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll");
    if (!kernelbase) {
        kernelbase = LoadLibraryW(L"kernelbase.dll");
    }
    if (!kernelbase) {
        return FALSE;
    }
    mo_hook_install((void **)&real_CreateProcessW, (LPVOID)hook_CreateProcessW,
                    kernelbase, "CreateProcessW");
    mo_hook_install((void **)&real_CreateProcessA, (LPVOID)hook_CreateProcessA,
                    kernelbase, "CreateProcessA");
    return TRUE;
}
