/*
 * Launch orchestration: Race, Isolated, Both and Inject modes.
 */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>

MoAppState g_app;

static void diag_report_breadcrumb(DWORD pid, MoLogFn log, void *ctx);
static void diag_dump_records(PVOID view, DWORD pid, MoLogFn log, void *ctx);

DWORD hooks_to_mask(const HookSettings *h)
{
    DWORD mask = 0;
    if (h->namedObjects) mask |= MO_HOOK_NAMED_OBJECTS;
    if (h->fileStrongMode) mask |= MO_HOOK_FILE_STRONG;
    if (h->registry) mask |= MO_HOOK_REGISTRY;
    if (h->denyTerminate) mask |= MO_HOOK_DENY_TERMINATE;
    if (h->hideFromEnum) mask |= MO_HOOK_HIDE_FROM_ENUM;
    if (h->windowHook) mask |= MO_HOOK_WINDOW;
    return mask;
}

static void target_stem(const TargetConfig *t, WCHAR *out, size_t outChars)
{
    WCHAR base[128];
    const WCHAR *dot;
    size_t len;

    if (t && t->name[0]) {
        mo_sanitize_name(t->name, out, outChars);
        return;
    }
    mo_sanitize_name(mo_path_basename(t->exePath), base, 128);
    dot = wcsrchr(base, L'.');
    len = dot ? (size_t)(dot - base) : wcslen(base);
    if (len >= outChars) {
        len = outChars - 1;
    }
    memcpy(out, base, len * sizeof(WCHAR));
    out[len] = 0;
}

BOOL app_isolation_root(const TargetConfig *t, WCHAR *out, size_t outChars)
{
    WCHAR appdata[1024];
    WCHAR root[1024];
    WCHAR stem[128];

    if (!mo_get_appdata_dir(appdata, 1024)) {
        return FALSE;
    }
    if (!mo_path_join(root, 1024, appdata, L"MultiOpenSandbox")) {
        return FALSE;
    }
    target_stem(t, stem, 128);
    return mo_path_join(out, outChars, root, stem);
}

BOOL app_instance_dir(const TargetConfig *t, int index, WCHAR *out, size_t outChars)
{
    WCHAR root[1024];
    WCHAR leaf[32];
    if (!app_isolation_root(t, root, 1024)) {
        return FALSE;
    }
    mo_swprintf(leaf, 32, L"instance_%d", index);
    return mo_path_join(out, outChars, root, leaf);
}

void app_reset_isolated(const TargetConfig *t, MoLogFn log, void *ctx)
{
    WCHAR root[1024];
    if (!app_isolation_root(t, root, 1024)) {
        mo_log(log, ctx, L"[隔离] 无法定位隔离目录");
        return;
    }
    if (mo_recursive_delete(root)) {
        mo_log(log, ctx, L"[隔离] 已删除 %ls", root);
    } else {
        mo_log(log, ctx, L"[隔离] 删除失败（可能有实例正在使用）: %ls", root);
    }
}

static HANDLE ensure_job(BOOL bindJob, MoLogFn log, void *ctx)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
    if (!bindJob) {
        return NULL;
    }
    if (g_app.job) {
        return g_app.job;
    }
    g_app.job = CreateJobObjectW(NULL, NULL);
    if (!g_app.job) {
        mo_log(log, ctx, L"[警告] CreateJobObject 失败 (错误 %lu)，实例不会随宿主退出而清理", GetLastError());
        return NULL;
    }
    memset(&info, 0, sizeof(info));
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(g_app.job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
        mo_log(log, ctx, L"[警告] 设置 Job 失败 (错误 %lu)", GetLastError());
        CloseHandle(g_app.job);
        g_app.job = NULL;
        return NULL;
    }
    return g_app.job;
}

static BOOL assign_job(HANDLE job, HANDLE process, DWORD pid, MoLogFn log, void *ctx)
{
    if (!job || !process) {
        return TRUE;
    }
    if (!AssignProcessToJobObject(job, process)) {
        mo_log(log, ctx, L"[警告] PID %lu 无法加入 Job（可能已在其他 Job 中，错误 %lu）", pid, GetLastError());
        return FALSE;
    }
    return TRUE;
}

void app_stop_all(MoLogFn log, void *ctx)
{
    if (!g_app.job) {
        mo_log(log, ctx, L"[停止] 当前没有由本宿主管理的实例组");
        return;
    }
    if (!TerminateJobObject(g_app.job, 1)) {
        mo_log(log, ctx, L"[停止] TerminateJobObject 失败 (错误 %lu)", GetLastError());
    }
    CloseHandle(g_app.job);
    g_app.job = NULL;
    mo_log(log, ctx, L"[停止] 已终止本宿主启动的全部实例");
}

/* Returns TRUE when the instance is still alive. */
static BOOL evaluate_instance(HANDLE process, DWORD pid, DWORD *exitCode)
{
    if (process) {
        DWORD wait = WaitForSingleObject(process, 0);
        if (wait == WAIT_TIMEOUT) {
            return TRUE;
        }
        if (exitCode) {
            *exitCode = 0;
            GetExitCodeProcess(process, exitCode);
        }
        return FALSE;
    }
    if (pid) {
        HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!p) {
            return FALSE;
        }
        DWORD wait = WaitForSingleObject(p, 0);
        BOOL alive = wait == WAIT_TIMEOUT;
        if (!alive && exitCode) {
            GetExitCodeProcess(p, exitCode);
        }
        CloseHandle(p);
        return alive;
    }
    return FALSE;
}

static BOOL strip_ext_stem(const WCHAR *exePath, WCHAR *out, size_t outChars)
{
    WCHAR base[260];
    const WCHAR *dot;
    size_t len;
    mo_sanitize_name(mo_path_basename(exePath), base, 260);
    dot = wcsrchr(base, L'.');
    len = dot ? (size_t)(dot - base) : wcslen(base);
    if (len >= outChars) {
        len = outChars - 1;
    }
    memcpy(out, base, len * sizeof(WCHAR));
    out[len] = 0;
    return len > 0;
}

typedef struct _Slot {
    BOOL attempted;
    BOOL started;
    BOOL preEvaluated;
    BOOL aliveResult;
    DWORD exitCodeResult;
    DWORD startTick;
    DWORD pid;
    HANDLE process;       /* closed after evaluation, may be NULL for helper-started */
    WCHAR error[MO_ERROR_TEXT_LEN];
    BOOL hasError;
} Slot;

typedef struct _DiagSlot {
    HANDLE mapping;
    PVOID view;
    WCHAR name[64];
} DiagSlot;

BOOL app_launch(const TargetConfig *t, int count, int stabilizeMs, BOOL bindJob,
                LaunchReport *rep, MoLogFn log, void *ctx)
{
    WCHAR workDir[1024];
    WORD machine = 0;
    BOOL isInject;
    BOOL isolated;
    BOOL useHelper = FALSE;
    WCHAR payload64[1024] = L"";
    WCHAR payload32[1024] = L"";
    WCHAR inject32[1024] = L"";
    WCHAR exeStem[260];
    DWORD hookMask;
    DWORD baseGroup;
    HANDLE job;
    Slot slots[MO_MAX_INSTANCES];
    DiagSlot diagSlots[MO_MAX_INSTANCES];
    HANDLE threads[MO_MAX_INSTANCES];
    int alive = 0;
    int i;

    memset(rep, 0, sizeof(*rep));
    rep->mode = t ? t->mode : MODE_RACE;
    memset(slots, 0, sizeof(slots));
    memset(diagSlots, 0, sizeof(diagSlots));
    memset(threads, 0, sizeof(threads));

    if (count <= 0) {
        count = 2;
    }
    if (count > MO_MAX_INSTANCES) {
        count = MO_MAX_INSTANCES;
    }
    rep->requested = count;
    g_app.launching = TRUE;

    if (!t || !t->exePath[0] || !mo_file_exists(t->exePath)) {
        report_error(rep, L"[E1001] 目标 exe 不存在: %ls", t ? t->exePath : L"(空)");
        mo_log(log, ctx, L"[E1001] 目标 exe 不存在: %ls", t ? t->exePath : L"(空)");
        g_app.launching = FALSE;
        return FALSE;
    }
    if (mo_contains_ci(t->exePath, L"\\WindowsApps\\")) {
        report_error(rep, L"[E1007] UWP / Microsoft Store 应用不支持: %ls", t->exePath);
        mo_log(log, ctx, L"[E1007] UWP / Microsoft Store 应用不支持");
        g_app.launching = FALSE;
        return FALSE;
    }

    if (t->workDir[0]) {
        wcsncpy(workDir, t->workDir, 1023);
        workDir[1023] = 0;
    } else {
        mo_path_dirname(t->exePath, workDir, 1024);
    }

    isInject = (t->mode == MODE_INJECT);
    isolated = (t->mode == MODE_ISOLATED || t->mode == MODE_BOTH);

    if (!strip_ext_stem(t->exePath, exeStem, 260)) {
        wcscpy(exeStem, L"target");
    }

    if (isInject) {
        if (!pe_machine(t->exePath, &machine)) {
            report_error(rep, L"[E1002] 无法识别目标位数（非法 PE 或权限不足）: %ls", t->exePath);
            mo_log(log, ctx, L"[E1002] 无法识别目标位数: %ls", t->exePath);
            g_app.launching = FALSE;
            return FALSE;
        }
        useHelper = (machine == IMAGE_FILE_MACHINE_I386);
        if (!payload_extract(useHelper ? NULL : payload64,
                             useHelper ? 0 : 1024,
                             useHelper ? payload32 : NULL,
                             useHelper ? 1024 : 0,
                             useHelper ? inject32 : NULL,
                             useHelper ? 1024 : 0, log, ctx)) {
            report_error(rep, L"[E1008] 内嵌 payload 提取失败");
            mo_log(log, ctx, L"[E1008] 内嵌 payload 提取或写入失败");
            g_app.launching = FALSE;
            return FALSE;
        }
    }

    /* Residual instance check (F2). */
    {
        DWORD residual[16];
        int n = find_processes_by_name(t->exePath, residual, 16);
        if (n > 0) {
            mo_log(log, ctx, L"[检测] 发现 %d 个同名的已有实例（PID 示例: %lu）", n, residual[0]);
            if (t->mode == MODE_RACE) {
                report_error(rep, L"[E1006] 已有 %d 个残留实例，Race 模式必败；请改用注入模式", n);
                mo_log(log, ctx, L"[E1006] 已有残留实例，Race 模式中止；请改用 Inject 模式");
                g_app.launching = FALSE;
                return FALSE;
            }
            if (t->mode == MODE_BOTH) {
                mo_log(log, ctx, L"[提示] 已有残留实例；隔离目录可为多个实例提供独立数据目录，继续尝试");
            }
        } else {
            mo_log(log, ctx, L"[检测] 没有发现同名残留实例");
        }
    }

    hookMask = hooks_to_mask(&t->hooks);
    baseGroup = 100000u + (DWORD)(GetTickCount64() % 800000ULL);
    job = ensure_job(bindJob, log, ctx);

    mo_log(log, ctx, L"[启动] %ls × %d，模式=%ls，Hook 掩码=0x%lX，工作目录=%ls",
           t->exePath, count, t->mode == MODE_RACE ? L"Race" :
           t->mode == MODE_ISOLATED ? L"Isolated" :
           t->mode == MODE_BOTH ? L"Both" : L"Inject", hookMask, workDir);

    for (i = 0; i < count; i++) {
        EnvOverride ov[16];
        int oc = 0;
        WCHAR groupStr[32];
        WCHAR hooksHex[16];
        WCHAR instDir[1024] = L"";
        WCHAR appdataSub[1024] = L"";
        WCHAR localSub[1024] = L"";
        WCHAR *env = NULL;
        WCHAR cmdline[4096];
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        BOOL created = FALSE;
        DWORD createErr = 0;
        Slot *slot = &slots[i];
        DWORD group = baseGroup + (DWORD)i;

        slot->attempted = TRUE;
        mo_swprintf(groupStr, 32, L"%lu", group);
        mo_swprintf(hooksHex, 16, L"%X", hookMask);

        ov[oc].name = MO_ENV_GROUP;
        ov[oc].value = groupStr;
        oc++;
        ov[oc].name = MO_ENV_HOOKS;
        ov[oc].value = hooksHex;
        oc++;
        if (t->hooks.fileStrongMode && t->hooks.strongSuffixes[0]) {
            ov[oc].name = MO_ENV_STRONG_SUFFIXES;
            ov[oc].value = t->hooks.strongSuffixes;
            oc++;
        }
        if (t->diag) {
            HANDLE dm;
            ov[oc].name = MO_ENV_DIAG;
            ov[oc].value = L"1";
            oc++;
            mo_swprintf(diagSlots[i].name, 64, L"%ls%lu_%d", MO_DIAG_MAP_PREFIX,
                        GetCurrentProcessId(), i);
            dm = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                    MO_DIAG_MAP_SIZE, diagSlots[i].name);
            if (dm) {
                diagSlots[i].mapping = dm;
                diagSlots[i].view = MapViewOfFile(dm, FILE_MAP_ALL_ACCESS, 0, 0, MO_DIAG_MAP_SIZE);
                if (diagSlots[i].view) {
                    MO_DIAG_HEADER *dh = (MO_DIAG_HEADER *)diagSlots[i].view;
                    memset(diagSlots[i].view, 0, MO_DIAG_MAP_SIZE);
                    dh->Magic = MO_DIAG_MAGIC;
                    dh->Version = MO_DIAG_VERSION;
                } else {
                    mo_log(log, ctx, L"[诊断] 宿主映射视图失败: %ls (错误 %lu)",
                           diagSlots[i].name, GetLastError());
                    CloseHandle(diagSlots[i].mapping);
                    diagSlots[i].mapping = NULL;
                }
            } else {
                mo_log(log, ctx, L"[诊断] 宿主创建映射失败: %ls (错误 %lu)",
                       diagSlots[i].name, GetLastError());
            }
            ov[oc].name = MO_ENV_DIAG_MAP;
            ov[oc].value = diagSlots[i].name;
            oc++;
        }
        if (t->hooks.hideFromEnum) {
            ov[oc].name = MO_ENV_HIDE_NAME;
            ov[oc].value = mo_path_basename(t->exePath);
            oc++;
        }
        if (isolated) {
            if (!app_instance_dir(t, i + 1, instDir, 1024)) {
                mo_swprintf(instDir, 1024, L"%ls", workDir);
            }
            mo_swprintf(appdataSub, 1024, L"%ls\\AppData\\Roaming", instDir);
            mo_swprintf(localSub, 1024, L"%ls\\AppData\\Local", instDir);
            mo_ensure_dir_tree(appdataSub);
            mo_ensure_dir_tree(localSub);
            {
                WCHAR tmpDir[1024];
                mo_swprintf(tmpDir, 1024, L"%ls\\AppData\\Local\\Temp", instDir);
                mo_ensure_dir_tree(tmpDir);
            }
            ov[oc].name = L"APPDATA";
            ov[oc].value = appdataSub;
            oc++;
            ov[oc].name = L"LOCALAPPDATA";
            ov[oc].value = localSub;
            oc++;
            ov[oc].name = L"USERPROFILE";
            ov[oc].value = instDir;
            oc++;
            {
                WCHAR tmpDir[1024];
                mo_swprintf(tmpDir, 1024, L"%ls\\AppData\\Local\\Temp", instDir);
                ov[oc].name = L"TEMP";
                ov[oc].value = tmpDir;
                oc++;
                ov[oc].name = L"TMP";
                ov[oc].value = tmpDir;
                oc++;
            }
        }

        mo_swprintf(cmdline, 4096, L"\"%ls\"%ls%ls", t->exePath,
                 t->args[0] ? L" " : L"", t->args);

        memset(&pi, 0, sizeof(pi));
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);

        if (isInject && useHelper) {
            EnvOverride helperOv[17];
            WCHAR *helperEnv;
            WCHAR errText[256] = L"";
            DWORD pid = 0;
            for (int k = 0; k < oc; k++) {
                helperOv[k] = ov[k];
            }
            helperOv[oc].name = L"MultiOpenInjectArgs";
            helperOv[oc].value = t->args;
            helperEnv = env_build(helperOv, oc + 1);
            if (!helperEnv) {
                mo_swprintf(slot->error, MO_ERROR_TEXT_LEN, L"[E1009] 实例 %d: 构造环境块失败", i + 1);
                slot->hasError = TRUE;
                continue;
            }
            if (run_inject32(job, inject32, t->exePath, workDir, payload32, helperEnv,
                             &pid, errText, 256, log, ctx)) {
                slot->pid = pid;
                slot->started = TRUE;
                slot->startTick = GetTickCount();
                /*
                 * 32-bit helper launches are sequential, and loading payload32
                 * can occasionally take seconds (AV scanning). Evaluate this
                 * instance right after its own observation window so later
                 * launches cannot make a healthy instance look like it exited
                 * before we checked it.
                 */
                if (stabilizeMs > 0) {
                    Sleep((DWORD)stabilizeMs);
                }
                slot->aliveResult = evaluate_instance(NULL, pid, &slot->exitCodeResult);
                slot->preEvaluated = TRUE;
            } else {
                mo_swprintf(slot->error, MO_ERROR_TEXT_LEN, L"[E1009] 实例 %d: %ls", i + 1,
                            errText[0] ? errText : L"32 位辅助注入失败");
                slot->hasError = TRUE;
            }
            HeapFree(GetProcessHeap(), 0, helperEnv);
            continue;
        }

        env = env_build(ov, oc);
        if (!env) {
            mo_swprintf(slot->error, MO_ERROR_TEXT_LEN, L"[E1011] 实例 %d: 构造环境块失败", i + 1);
            slot->hasError = TRUE;
            continue;
        }
        created = CreateProcessW(t->exePath, cmdline, NULL, NULL, FALSE,
                                 CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env, workDir,
                                 &si, &pi);
        createErr = GetLastError();
        HeapFree(GetProcessHeap(), 0, env);
        if (!created) {
            mo_swprintf(slot->error, MO_ERROR_TEXT_LEN, L"[E1011] 实例 %d: CreateProcess 失败 (错误 %lu)",
                     i + 1, createErr);
            slot->hasError = TRUE;
            continue;
        }
        slot->pid = pi.dwProcessId;

        if (isInject) {
            DWORD winErr = 0;
            DWORD inj = inject_dll_into_process(pi.hProcess, pi.dwProcessId, payload64, &winErr);
            if (inj != 0) {
                if (inj == 5 || inj == 6) { /* LOADLIB_ZERO / NOT_LOADED */
                    mo_swprintf(slot->error, MO_ERROR_TEXT_LEN,
                             L"[E1004] 实例 %d: LoadLibrary 远程返回 0 或模块未加载 (Win32 错误 %lu)", i + 1, winErr);
                } else if (inj == 4) {
                    mo_swprintf(slot->error, MO_ERROR_TEXT_LEN,
                             L"[E1003] 实例 %d: 注入等待超时，payload 初始化可能卡住", i + 1);
                } else {
                    mo_swprintf(slot->error, MO_ERROR_TEXT_LEN,
                             L"[E1003] 实例 %d: 注入失败（错误码 %lu，Win32 错误 %lu）", i + 1, inj, winErr);
                }
                slot->hasError = TRUE;
                TerminateProcess(pi.hProcess, 1);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                continue;
            }
        }

        assign_job(job, pi.hProcess, pi.dwProcessId, log, ctx);
        threads[i] = pi.hThread;
        slot->process = pi.hProcess;
    }

    /* Resume every suspended instance as quickly as possible (Race). */
    for (i = 0; i < count; i++) {
        if (threads[i]) {
            ResumeThread(threads[i]);
            CloseHandle(threads[i]);
            threads[i] = NULL;
            slots[i].started = TRUE;
            slots[i].startTick = GetTickCount();
        }
    }

    if (stabilizeMs < 0) {
        stabilizeMs = MO_DEFAULT_STABILIZE_MS;
    }

    for (i = 0; i < count; i++) {
        Slot *slot = &slots[i];
        if (!slot->attempted || slot->hasError) {
            if (slot->hasError) {
                report_error(rep, L"%ls", slot->error);
                mo_log(log, ctx, L"%ls", slot->error);
            }
            if (slot->process) {
                CloseHandle(slot->process);
                slot->process = NULL;
            }
            continue;
        }
        if (slot->process || slot->pid) {
            DWORD exitCode = 0;
            BOOL isAlive;
            if (slot->preEvaluated) {
                isAlive = slot->aliveResult;
                exitCode = slot->exitCodeResult;
            } else {
                if (stabilizeMs > 0 && slot->started) {
                    DWORD elapsed = GetTickCount() - slot->startTick;
                    if (elapsed < (DWORD)stabilizeMs) {
                        Sleep((DWORD)stabilizeMs - elapsed);
                    }
                }
                isAlive = evaluate_instance(slot->process, slot->pid, &exitCode);
            }
            if (isAlive) {
                if (rep->count < MO_MAX_INSTANCES) {
                    rep->pids[rep->count++] = slot->pid;
                }
                alive++;
                mo_log(log, ctx, L"[成功] 实例 %d PID=%lu 运行中", i + 1, slot->pid);
            } else {
                WCHAR err[MO_ERROR_TEXT_LEN];
                if (isInject) {
                    mo_swprintf(err, MO_ERROR_TEXT_LEN,
                             L"[E1005] 实例 %d (PID=%lu) 启动后秒退，退出码 %lu (0x%08lX)；请检查 Hook 开关或启用诊断",
                             i + 1, slot->pid, exitCode, exitCode);
                } else {
                    mo_swprintf(err, MO_ERROR_TEXT_LEN,
                             L"[E1005] 实例 %d (PID=%lu) 启动后秒退，退出码 %lu (0x%08lX)；%ls 模式未注入 Hook，目标仍受命名对象/文件/窗口锁限制时请改用 Inject + namedObjects",
                             i + 1, slot->pid, exitCode, exitCode,
                             t->mode == MODE_ISOLATED ? L"Isolated" :
                             (t->mode == MODE_BOTH ? L"Both" : L"Race"));
                }
                report_error(rep, L"%ls", err);
                mo_log(log, ctx, L"%ls", err);
            }
        }
        if (slot->process) {
            CloseHandle(slot->process);
            slot->process = NULL;
        }
    }

    rep->succeeded = alive;
    rep->failed = count - alive;
    mo_log(log, ctx, L"[汇总] 请求 %d，成功 %d，失败 %d", count, alive, count - alive);

    if (t->diag) {
        for (i = 0; i < count; i++) {
            if (diagSlots[i].view && slots[i].pid && slots[i].attempted && !slots[i].hasError) {
                diag_report_breadcrumb(slots[i].pid, log, ctx);
                diag_dump_records(diagSlots[i].view, slots[i].pid, log, ctx);
            }
        }
    }
    for (i = 0; i < count; i++) {
        if (diagSlots[i].view) {
            UnmapViewOfFile(diagSlots[i].view);
        }
        if (diagSlots[i].mapping) {
            CloseHandle(diagSlots[i].mapping);
        }
    }

    g_app.launching = FALSE;
    return alive > 0;
}

/* ---- Diagnostics reader ---- */

static const WCHAR *hook_id_name(ULONG id)
{
    static const WCHAR *names[] = {
        L"未知",
        L"NtCreateMutant", L"NtOpenMutant",
        L"NtCreateEvent", L"NtOpenEvent",
        L"NtCreateSemaphore", L"NtOpenSemaphore",
        L"NtCreateSection", L"NtOpenSection",
        L"NtCreateTimer", L"NtOpenTimer",
        L"NtCreateNamedPipeFile",
        L"NtCreateFile", L"NtOpenFile",
        L"NtCreateKey", L"NtOpenKey", L"NtOpenKeyEx",
        L"NtOpenProcess", L"NtQuerySystemInformation",
        L"FindWindowW", L"FindWindowA", L"FindWindowExW", L"FindWindowExA",
        L"CreateWindowExW", L"CreateWindowExA", L"RegisterClassExW", L"RegisterClassExA",
        L"CreateProcessW", L"CreateProcessA"
    };
    if (id < sizeof(names) / sizeof(names[0])) {
        return names[id];
    }
    return L"未知";
}

static void diag_report_breadcrumb(DWORD pid, MoLogFn log, void *ctx)
{
    WCHAR base[512];
    WCHAR path[700];
    HANDLE file = INVALID_HANDLE_VALUE;
    struct {
        DWORD Stage;
        DWORD WinError;
        WCHAR MapName[64];
    } bc;
    DWORD got = 0;

    if (mo_get_localappdata_dir(base, 512)) {
        mo_swprintf(path, 700, L"%ls\\MultiOpen\\diag_fail_%lu.txt", base, pid);
        file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (file == INVALID_HANDLE_VALUE) {
        DWORD n = GetEnvironmentVariableW(L"TEMP", base, 512);
        if (n > 0 && n < 512) {
            mo_swprintf(path, 700, L"%ls\\MultiOpen\\diag_fail_%lu.txt", base, pid);
            file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        }
    }
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    memset(&bc, 0, sizeof(bc));
    if (ReadFile(file, &bc, sizeof(bc), &got, NULL) && got >= 8) {
        mo_log(log, ctx, L"[诊断] PID %lu: payload 诊断状态 阶段=%lu Win32错误=%lu 名称=%ls",
               pid, bc.Stage, bc.WinError, bc.MapName[0] ? bc.MapName : L"(未生成)");
    }
    CloseHandle(file);
    DeleteFileW(path);
}

static void diag_dump_records(PVOID view, DWORD pid, MoLogFn log, void *ctx)
{
    MO_DIAG_HEADER *hdr = (MO_DIAG_HEADER *)view;
    LONG total;
    LONG start;
    LONG idx;

    if (!hdr) {
        return;
    }
    if (hdr->Magic != MO_DIAG_MAGIC || hdr->Version != MO_DIAG_VERSION) {
        mo_log(log, ctx, L"[诊断] PID %lu: 映射头无效 (magic=0x%lX version=%lu)",
               pid, hdr->Magic, hdr->Version);
        return;
    }
    total = hdr->WriteIndex;
    if (total < 0) {
        total = 0;
    }
    start = total > MO_DIAG_SLOTS ? total - MO_DIAG_SLOTS : 0;
    if (start < total - 128) {
        start = total - 128;
    }
    mo_log(log, ctx, L"[诊断] PID %lu: 共 %ld 条记录（显示最后 %ld 条）", pid, total,
           total - start);
    for (idx = start; idx < total; idx++) {
        MO_DIAG_RECORD *rec = (MO_DIAG_RECORD *)((BYTE *)view + MO_DIAG_HEADER_SIZE) +
                              (idx % MO_DIAG_SLOTS);
        FILETIME ft, local;
        SYSTEMTIME st;
        WCHAR ts[32] = L"";
        if ((LONG)rec->Commit != idx + 1) {
            continue;
        }
        ft.dwLowDateTime = rec->TimestampLow;
        ft.dwHighDateTime = rec->TimestampHigh;
        FileTimeToLocalFileTime(&ft, &local);
        FileTimeToSystemTime(&local, &st);
        mo_swprintf(ts, 32, L"%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        mo_log(log, ctx, L"[诊断] PID %lu T%ls %ls 状态=0x%08lX 名称=%ls",
               rec->ProcessId, ts, hook_id_name(rec->HookId), (ULONG)rec->Status,
               rec->Name[0] ? rec->Name : L"(空)");
    }
}
