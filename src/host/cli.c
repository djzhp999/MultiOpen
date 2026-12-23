/*
 * Command line interface.
 *
 *   MultiOpen.exe --cli launch --exe <path> [--args "..."] [--dir "..."]
 *                 [--count N] [--mode race|isolated|both|inject]
 *                 [--hooks all|none|namedObjects,fileStrong,registry,...]
 *                 [--strong-suffixes ".lock;.pid"] [--stabilize MS]
 *                 [--diag] [--wait] [--config path] [--target name]
 *   MultiOpen.exe --cli instances --exe <path>
 *   MultiOpen.exe --cli reset --exe <path>
 *   MultiOpen.exe --cli version
 */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>

static void console_init(void)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == NULL || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            out = GetStdHandle(STD_OUTPUT_HANDLE);
            (void)out;
        }
    }
    SetConsoleOutputCP(CP_UTF8);
}

static void out_line(const WCHAR *s)
{
    log_console_line(s);
}

static void usage(void)
{
    out_line(L"MultiOpen 0.1.0 - 通用 Windows 程序多开器");
    out_line(L"");
    out_line(L"用法:");
    out_line(L"  MultiOpen.exe                                    打开图形界面");
    out_line(L"  MultiOpen.exe --cli launch --exe <路径> [选项]     启动实例");
    out_line(L"  MultiOpen.exe --cli instances --exe <路径>        列出同名进程");
    out_line(L"  MultiOpen.exe --cli reset --exe <路径>            删除隔离数据");
    out_line(L"  MultiOpen.exe --cli version                       显示版本");
    out_line(L"");
    out_line(L"launch 选项:");
    out_line(L"  --args <字符串>            启动参数（整段）");
    out_line(L"  --dir <目录>               工作目录（默认 exe 所在目录）");
    out_line(L"  --count <N>                实例数（默认 2，最大 64）");
    out_line(L"  --mode race|isolated|both|inject   启动模式（默认 race）");
    out_line(L"  --hooks <列表>             逗号分隔: namedObjects,fileStrong,registry,");
    out_line(L"                             denyTerminate,hideFromEnum,windowHook,all,none");
    out_line(L"                             （默认仅 namedObjects）");
    out_line(L"  --strong-suffixes <列表>   强模式文件后缀，分号分隔");
    out_line(L"  --stabilize <毫秒>         启动后观察时长（默认 800）");
    out_line(L"  --diag                     启用诊断并打印 payload 日志");
    out_line(L"  --wait                     绑定 Job 并等待实例全部退出（Ctrl+C 可结束）");
    out_line(L"  --config <路径>            指定配置文件");
    out_line(L"  --target <名称>            使用配置文件中已保存的目标");
    out_line(L"");
    out_line(L"退出码: 0 成功 / 1 部分成功 / 2 失败或用法错误");
}

static LaunchMode parse_mode(const WCHAR *s)
{
    if (_wcsicmp(s, L"isolated") == 0) return MODE_ISOLATED;
    if (_wcsicmp(s, L"both") == 0) return MODE_BOTH;
    if (_wcsicmp(s, L"inject") == 0) return MODE_INJECT;
    return MODE_RACE;
}

static void parse_hooks(const WCHAR *s, HookSettings *h)
{
    WCHAR copy[512];
    WCHAR *p;
    if (!s || !s[0]) {
        return;
    }
    wcsncpy(copy, s, 511);
    copy[511] = 0;
    if (_wcsicmp(copy, L"none") == 0) {
        h->namedObjects = h->fileStrongMode = h->registry = FALSE;
        h->denyTerminate = h->hideFromEnum = h->windowHook = FALSE;
        return;
    }
    if (_wcsicmp(copy, L"all") == 0) {
        h->namedObjects = h->fileStrongMode = h->registry = TRUE;
        h->denyTerminate = h->hideFromEnum = h->windowHook = TRUE;
        return;
    }
    /* Tokens are additive on top of the default switch set. */
    p = copy;
    while (p && *p) {
        WCHAR *comma = wcschr(p, L',');
        if (comma) {
            *comma = 0;
        }
        mo_trim(p);
        if (_wcsicmp(p, L"namedObjects") == 0) h->namedObjects = TRUE;
        else if (_wcsicmp(p, L"fileStrong") == 0 || _wcsicmp(p, L"fileLock") == 0 ||
                 _wcsicmp(p, L"fileStrongMode") == 0) h->fileStrongMode = TRUE;
        else if (_wcsicmp(p, L"registry") == 0) h->registry = TRUE;
        else if (_wcsicmp(p, L"denyTerminate") == 0) h->denyTerminate = TRUE;
        else if (_wcsicmp(p, L"hideFromEnum") == 0) h->hideFromEnum = TRUE;
        else if (_wcsicmp(p, L"windowHook") == 0) h->windowHook = TRUE;
        p = comma ? comma + 1 : NULL;
    }
}

static BOOL any_alive(const LaunchReport *rep)
{
    for (int i = 0; i < rep->count; i++) {
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, rep->pids[i]);
        if (!p) {
            continue;
        }
        DWORD wait = WaitForSingleObject(p, 0);
        CloseHandle(p);
        if (wait == WAIT_TIMEOUT) {
            return TRUE;
        }
    }
    return FALSE;
}

static int cmd_launch(int argc, WCHAR **argv)
{
    WCHAR exe[1024] = L"";
    WCHAR args[2048] = L"";
    WCHAR dir[1024] = L"";
    WCHAR configPath[1024] = L"";
    WCHAR targetName[128] = L"";
    WCHAR hooksArg[512] = L"";
    WCHAR suffixArg[256] = L"";
    WCHAR modeArg[32] = L"";
    DWORD count = 0;
    DWORD stabilize = MO_DEFAULT_STABILIZE_MS;
    BOOL diag = FALSE, waitExit = FALSE;
    TargetConfig t;
    AppConfig cfg;
    AppConfig *useCfg = NULL;
    LaunchReport rep;
    int rc;

    for (int i = 2; i < argc; i++) {
        const WCHAR *a = argv[i];
        const WCHAR *v = (i + 1 < argc) ? argv[i + 1] : L"";
        if (_wcsicmp(a, L"--cli") == 0) continue;
        if (_wcsicmp(a, L"--exe") == 0) { wcsncpy(exe, v, 1023); i++; }
        else if (_wcsicmp(a, L"--args") == 0) { wcsncpy(args, v, 2047); i++; }
        else if (_wcsicmp(a, L"--dir") == 0) { wcsncpy(dir, v, 1023); i++; }
        else if (_wcsicmp(a, L"--count") == 0) { count = (DWORD)wcstoul(v, NULL, 10); i++; }
        else if (_wcsicmp(a, L"--mode") == 0) { wcsncpy(modeArg, v, 31); i++; }
        else if (_wcsicmp(a, L"--hooks") == 0) { wcsncpy(hooksArg, v, 511); i++; }
        else if (_wcsicmp(a, L"--strong-suffixes") == 0) { wcsncpy(suffixArg, v, 255); i++; }
        else if (_wcsicmp(a, L"--stabilize") == 0) { stabilize = (DWORD)wcstoul(v, NULL, 10); i++; }
        else if (_wcsicmp(a, L"--config") == 0) { wcsncpy(configPath, v, 1023); i++; }
        else if (_wcsicmp(a, L"--target") == 0) { wcsncpy(targetName, v, 127); i++; }
        else if (_wcsicmp(a, L"--diag") == 0) { diag = TRUE; }
        else if (_wcsicmp(a, L"--wait") == 0) { waitExit = TRUE; }
    }

    if (configPath[0]) {
        wcsncpy(g_app.configPath, configPath, 1023);
    }
    if (targetName[0] || configPath[0]) {
        useCfg = &cfg;
        config_load(&cfg, g_app.configPath, log_console, NULL);
    }

    if (targetName[0]) {
        int found = -1;
        for (int i = 0; i < cfg.targetCount; i++) {
            if (_wcsicmp(cfg.targets[i].name, targetName) == 0 ||
                _wcsicmp(cfg.targets[i].exePath, targetName) == 0) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            out_line(L"[错误] 配置中没有该目标");
            return 2;
        }
        t = cfg.targets[found];
    } else {
        if (!exe[0]) {
            out_line(L"[错误] 缺少 --exe（或 --target）");
            usage();
            return 2;
        }
        target_defaults_from_exe(&t, exe);
    }
    if (args[0]) wcscpy(t.args, args);
    if (dir[0]) wcscpy(t.workDir, dir);
    if (modeArg[0]) t.mode = parse_mode(modeArg);
    if (count > 0) t.count = (int)count;
    if (hooksArg[0]) parse_hooks(hooksArg, &t.hooks);
    if (suffixArg[0]) {
        wcsncpy(t.hooks.strongSuffixes, suffixArg, 255);
        t.hooks.strongSuffixes[255] = 0;
    }
    if (diag) t.diag = TRUE;
    if (t.count > MO_MAX_INSTANCES) t.count = MO_MAX_INSTANCES;

    (void)useCfg;
    rc = app_launch(&t, t.count, (int)stabilize, waitExit, &rep, log_console, NULL) ? 0 : 2;
    if (rep.succeeded > 0 && rep.succeeded < rep.requested) {
        rc = 1;
    }
    if (rep.succeeded == rep.requested && rep.requested > 0) {
        rc = 0;
    }
    if (rep.succeeded == 0) {
        rc = 2;
    }

    if (waitExit && rep.succeeded > 0) {
        out_line(L"[等待] 实例运行中，Ctrl+C 结束；实例全部退出后本进程退出");
        while (any_alive(&rep)) {
            Sleep(400);
        }
        out_line(L"[等待] 全部实例已退出");
    }
    return rc;
}

static int cmd_instances(int argc, WCHAR **argv)
{
    WCHAR exe[1024] = L"";
    DWORD pids[64];
    int n;
    WCHAR line[256];
    for (int i = 2; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--exe") == 0 && i + 1 < argc) {
            wcsncpy(exe, argv[++i], 1023);
        }
    }
    if (!exe[0]) {
        out_line(L"[错误] 缺少 --exe");
        return 2;
    }
    n = find_processes_by_name(exe, pids, 64);
    mo_swprintf(line, 256, L"[检测] 找到 %d 个实例", n);
    out_line(line);
    for (int i = 0; i < n && i < 64; i++) {
        mo_swprintf(line, 256, L"  PID %lu", pids[i]);
        out_line(line);
    }
    return n > 0 ? 0 : 1;
}

static int cmd_reset(int argc, WCHAR **argv)
{
    WCHAR exe[1024] = L"";
    WCHAR name[128] = L"";
    WCHAR configPath[1024] = L"";
    WCHAR targetName[128] = L"";
    TargetConfig t;
    AppConfig cfg;
    for (int i = 2; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--exe") == 0 && i + 1 < argc) {
            wcsncpy(exe, argv[++i], 1023);
        } else if (_wcsicmp(argv[i], L"--name") == 0 && i + 1 < argc) {
            wcsncpy(name, argv[++i], 127);
        } else if (_wcsicmp(argv[i], L"--config") == 0 && i + 1 < argc) {
            wcsncpy(configPath, argv[++i], 1023);
        } else if (_wcsicmp(argv[i], L"--target") == 0 && i + 1 < argc) {
            wcsncpy(targetName, argv[++i], 127);
        }
    }
    if (targetName[0]) {
        if (configPath[0]) {
            wcsncpy(g_app.configPath, configPath, 1023);
        }
        config_load(&cfg, g_app.configPath, log_console, NULL);
        for (int i = 0; i < cfg.targetCount; i++) {
            if (_wcsicmp(cfg.targets[i].name, targetName) == 0) {
                t = cfg.targets[i];
                app_reset_isolated(&t, log_console, NULL);
                return 0;
            }
        }
        out_line(L"[错误] 配置中没有该目标");
        return 2;
    }
    if (!exe[0]) {
        out_line(L"[错误] 缺少 --exe");
        return 2;
    }
    target_defaults_from_exe(&t, exe);
    if (name[0]) {
        wcsncpy(t.name, name, 127);
    }
    app_reset_isolated(&t, log_console, NULL);
    return 0;
}

int cli_main(int argc, WCHAR **argv)
{
    console_init();
    if (argc < 2) {
        usage();
        return 2;
    }
    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--config") == 0 && i + 1 < argc) {
            wcsncpy(g_app.configPath, argv[i + 1], 1023);
            break;
        }
    }
    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--cli") == 0) {
            continue;
        }
        if (_wcsicmp(argv[i], L"launch") == 0) return cmd_launch(argc, argv);
        if (_wcsicmp(argv[i], L"instances") == 0) return cmd_instances(argc, argv);
        if (_wcsicmp(argv[i], L"reset") == 0) return cmd_reset(argc, argv);
        if (_wcsicmp(argv[i], L"version") == 0 || _wcsicmp(argv[i], L"--version") == 0) {
            out_line(L"MultiOpen " MO_VERSION_STRING);
            return 0;
        }
        if (_wcsicmp(argv[i], L"help") == 0 || _wcsicmp(argv[i], L"--help") == 0 ||
            _wcsicmp(argv[i], L"-h") == 0) {
            usage();
            return 0;
        }
        break;
    }
    usage();
    return 2;
}
