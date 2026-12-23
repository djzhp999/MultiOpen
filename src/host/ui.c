/*
 * Win32 GUI for MultiOpen.
 *
 * A single fixed-layout window: saved targets on the left, target settings on
 * the right, a log pane at the bottom. Launching runs on a worker thread so
 * the window keeps repainting while the host waits for injected instances.
 */
#include "app.h"
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>

#define IDC_TARGET_LIST    1001
#define IDC_BTN_SAVE       1002
#define IDC_BTN_DELETE     1003
#define IDC_BTN_OPENDIR    1004
#define IDC_BTN_CLEARLOG   1005
#define IDC_BTN_RESET_IFACE 1006

#define IDC_EXE            1010
#define IDC_BROWSE         1011
#define IDC_ARGS           1012
#define IDC_WORKDIR        1013
#define IDC_COUNT          1014
#define IDC_MODE           1015
#define IDC_CHK_NAMED      1016
#define IDC_CHK_FILESTRONG 1017
#define IDC_CHK_REGISTRY   1018
#define IDC_CHK_DENYTERM   1019
#define IDC_CHK_HIDE       1020
#define IDC_CHK_WINDOW     1021
#define IDC_STRONG         1022
#define IDC_CHK_DIAG       1023
#define IDC_BTN_START      1024
#define IDC_BTN_STOP       1025
#define IDC_BTN_SCAN       1026
#define IDC_LOG            1027
#define IDC_STATUS         1029

#define WM_APP_LOG  (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

static HWND g_hwnd;
static HINSTANCE g_inst;
static HFONT g_font;

typedef struct _WorkCtx {
    HWND hwnd;
    TargetConfig target;
    int count;
} WorkCtx;

static void append_log_direct(const WCHAR *line)
{
    HWND log = GetDlgItem(g_hwnd, IDC_LOG);
    int len;
    if (!log) {
        return;
    }
    len = GetWindowTextLengthW(log);
    SendMessageW(log, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(log, EM_REPLACESEL, FALSE, (LPARAM)line);
    SendMessageW(log, EM_REPLACESEL, FALSE, (LPARAM)L"\r\n");
    SendMessageW(log, EM_SCROLLCARET, 0, 0);
}

static void ui_log_cb(void *ctx, const WCHAR *line)
{
    size_t n;
    WCHAR *copy;
    if (!line) {
        return;
    }
    n = wcslen(line) + 1;
    copy = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, n * sizeof(WCHAR));
    if (!copy) {
        return;
    }
    memcpy(copy, line, n * sizeof(WCHAR));
    if (!PostMessageW((HWND)ctx, WM_APP_LOG, 0, (LPARAM)copy)) {
        HeapFree(GetProcessHeap(), 0, copy);
    }
}

static HWND make_ctl(const WCHAR *cls, const WCHAR *text, DWORD style, int x, int y, int w, int h,
                     int id, DWORD exStyle)
{
    HWND ctl = CreateWindowExW(exStyle, cls, text, style | WS_CHILD | WS_VISIBLE, x, y, w, h,
                               g_hwnd, (HMENU)(INT_PTR)id, g_inst, NULL);
    if (ctl && g_font) {
        SendMessageW(ctl, WM_SETFONT, (WPARAM)g_font, TRUE);
    }
    return ctl;
}

static void make_label(const WCHAR *text, int x, int y, int w, int h)
{
    make_ctl(L"STATIC", text, SS_LEFT, x, y, w, h, 0, 0);
}

static int find_target_index(const WCHAR *exePath)
{
    for (int i = 0; i < g_app.cfg.targetCount; i++) {
        if (_wcsicmp(g_app.cfg.targets[i].exePath, exePath) == 0) {
            return i;
        }
    }
    return -1;
}

static void refresh_target_list(int selectIndex)
{
    int count = g_app.cfg.targetCount;
    HWND list = GetDlgItem(g_hwnd, IDC_TARGET_LIST);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < count; i++) {
        SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)g_app.cfg.targets[i].name);
    }
    if (selectIndex >= 0 && selectIndex < count) {
        SendMessageW(list, LB_SETCURSEL, (WPARAM)selectIndex, 0);
    } else if (count > 0) {
        selectIndex = 0;
        SendMessageW(list, LB_SETCURSEL, 0, 0);
    }
    if (selectIndex >= 0 && selectIndex < count) {
        const TargetConfig *t = &g_app.cfg.targets[selectIndex];
        WCHAR num[16];
        SetDlgItemTextW(g_hwnd, IDC_EXE, t->exePath);
        SetDlgItemTextW(g_hwnd, IDC_ARGS, t->args);
        SetDlgItemTextW(g_hwnd, IDC_WORKDIR, t->workDir);
        mo_swprintf(num, 16, L"%d", t->count);
        SetDlgItemTextW(g_hwnd, IDC_COUNT, num);
        SendDlgItemMessageW(g_hwnd, IDC_MODE, CB_SETCURSEL, (WPARAM)t->mode, 0);
        CheckDlgButton(g_hwnd, IDC_CHK_NAMED, t->hooks.namedObjects ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hwnd, IDC_CHK_FILESTRONG, t->hooks.fileStrongMode ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hwnd, IDC_CHK_REGISTRY, t->hooks.registry ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hwnd, IDC_CHK_DENYTERM, t->hooks.denyTerminate ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hwnd, IDC_CHK_HIDE, t->hooks.hideFromEnum ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hwnd, IDC_CHK_WINDOW, t->hooks.windowHook ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hwnd, IDC_CHK_DIAG, t->diag ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(g_hwnd, IDC_STRONG, t->hooks.strongSuffixes);
    }
}

static BOOL collect_target(TargetConfig *t, BOOL complain, BOOL requireExe)
{
    WCHAR exe[1024];
    WCHAR args[2048];
    WCHAR dir[1024];
    WCHAR cnt[32];
    WCHAR strong[256];
    DWORD count = 2;

    GetDlgItemTextW(g_hwnd, IDC_EXE, exe, 1024);
    GetDlgItemTextW(g_hwnd, IDC_ARGS, args, 2048);
    GetDlgItemTextW(g_hwnd, IDC_WORKDIR, dir, 1024);
    GetDlgItemTextW(g_hwnd, IDC_COUNT, cnt, 32);
    GetDlgItemTextW(g_hwnd, IDC_STRONG, strong, 256);

    if (!exe[0]) {
        if (complain) {
            append_log_direct(L"[提示] 请先选择目标 exe");
        }
        return FALSE;
    }
    if (requireExe && !mo_file_exists(exe)) {
        if (complain) {
            append_log_direct(L"[E1001] 目标 exe 不存在，请检查路径");
        }
        return FALSE;
    }
    if (!mo_parse_u32(cnt, &count) || count == 0 || count > MO_MAX_INSTANCES) {
        if (complain) {
            append_log_direct(L"[提示] 实例数必须是 1 到 64 之间的整数");
        }
        return FALSE;
    }

    target_defaults_from_exe(t, exe);
    for (int i = 0; i < g_app.cfg.targetCount; i++) {
        if (_wcsicmp(g_app.cfg.targets[i].exePath, exe) == 0) {
            wcsncpy(t->name, g_app.cfg.targets[i].name, 127);
            t->name[127] = 0;
            break;
        }
    }
    wcsncpy(t->args, args, 2047);
    t->args[2047] = 0;
    if (dir[0]) {
        wcsncpy(t->workDir, dir, 1023);
        t->workDir[1023] = 0;
    }
    t->count = (int)count;
    {
        LRESULT sel = SendDlgItemMessageW(g_hwnd, IDC_MODE, CB_GETCURSEL, 0, 0);
        t->mode = (sel == CB_ERR || sel >= MODE_COUNT) ? MODE_RACE : (LaunchMode)sel;
    }
    t->hooks.namedObjects = IsDlgButtonChecked(g_hwnd, IDC_CHK_NAMED) == BST_CHECKED;
    t->hooks.fileStrongMode = IsDlgButtonChecked(g_hwnd, IDC_CHK_FILESTRONG) == BST_CHECKED;
    t->hooks.registry = IsDlgButtonChecked(g_hwnd, IDC_CHK_REGISTRY) == BST_CHECKED;
    t->hooks.denyTerminate = IsDlgButtonChecked(g_hwnd, IDC_CHK_DENYTERM) == BST_CHECKED;
    t->hooks.hideFromEnum = IsDlgButtonChecked(g_hwnd, IDC_CHK_HIDE) == BST_CHECKED;
    t->hooks.windowHook = IsDlgButtonChecked(g_hwnd, IDC_CHK_WINDOW) == BST_CHECKED;
    t->diag = IsDlgButtonChecked(g_hwnd, IDC_CHK_DIAG) == BST_CHECKED;
    wcsncpy(t->hooks.strongSuffixes, strong, 255);
    t->hooks.strongSuffixes[255] = 0;
    return TRUE;
}

static DWORD WINAPI launch_worker(LPVOID param)
{
    WorkCtx *w = (WorkCtx *)param;
    LaunchReport *rep = (LaunchReport *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(LaunchReport));
    if (rep) {
        app_launch(&w->target, w->count, MO_DEFAULT_STABILIZE_MS, TRUE, rep, ui_log_cb, w->hwnd);
    }
    PostMessageW(w->hwnd, WM_APP_DONE, 0, (LPARAM)rep);
    HeapFree(GetProcessHeap(), 0, w);
    return 0;
}

static void on_browse(void)
{
    WCHAR file[1024];
    OPENFILENAMEW ofn;
    file[0] = 0;
    GetDlgItemTextW(g_hwnd, IDC_EXE, file, 1024);
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"可执行文件 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"选择目标程序";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    ofn.lpstrDefExt = L"exe";
    if (!GetOpenFileNameW(&ofn)) {
        return;
    }
    SetDlgItemTextW(g_hwnd, IDC_EXE, file);
    {
        WCHAR dir[1024];
        WCHAR cur[1024];
        mo_path_dirname(file, dir, 1024);
        GetDlgItemTextW(g_hwnd, IDC_WORKDIR, cur, 1024);
        if (!cur[0]) {
            SetDlgItemTextW(g_hwnd, IDC_WORKDIR, dir);
        }
    }
}

static void on_save_target(void)
{
    TargetConfig t;
    if (!collect_target(&t, TRUE, FALSE)) {
        return;
    }
    if (!config_upsert(&g_app.cfg, &t)) {
        append_log_direct(L"[配置] 目标数量已达上限");
        return;
    }
    config_save(&g_app.cfg, g_app.configPath, ui_log_cb, g_hwnd);
    refresh_target_list(find_target_index(t.exePath));
    append_log_direct(L"[配置] 已保存目标");
}

static void on_delete_target(void)
{
    LRESULT sel = SendDlgItemMessageW(g_hwnd, IDC_TARGET_LIST, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel >= g_app.cfg.targetCount) {
        return;
    }
    for (int i = (int)sel; i + 1 < g_app.cfg.targetCount; i++) {
        g_app.cfg.targets[i] = g_app.cfg.targets[i + 1];
    }
    g_app.cfg.targetCount--;
    config_save(&g_app.cfg, g_app.configPath, ui_log_cb, g_hwnd);
    refresh_target_list(g_app.cfg.targetCount > 0 ? 0 : -1);
    append_log_direct(L"[配置] 已删除目标");
}

static void on_start(void)
{
    TargetConfig t;
    WorkCtx *w;
    HANDLE thread;

    if (g_app.launching) {
        return;
    }
    if (!collect_target(&t, TRUE, TRUE)) {
        return;
    }
    config_upsert(&g_app.cfg, &t);
    config_save(&g_app.cfg, g_app.configPath, ui_log_cb, g_hwnd);
    refresh_target_list(find_target_index(t.exePath));

    w = (WorkCtx *)HeapAlloc(GetProcessHeap(), 0, sizeof(WorkCtx));
    if (!w) {
        return;
    }
    w->hwnd = g_hwnd;
    w->target = t;
    w->count = t.count;
    g_app.launching = TRUE;
    EnableWindow(GetDlgItem(g_hwnd, IDC_BTN_START), FALSE);
    SetDlgItemTextW(g_hwnd, IDC_STATUS, L"正在启动...");
    thread = CreateThread(NULL, 0, launch_worker, w, 0, NULL);
    if (!thread) {
        g_app.launching = FALSE;
        EnableWindow(GetDlgItem(g_hwnd, IDC_BTN_START), TRUE);
        HeapFree(GetProcessHeap(), 0, w);
        append_log_direct(L"[错误] 无法创建启动线程");
        return;
    }
    CloseHandle(thread);
}

static void on_scan(void)
{
    TargetConfig t;
    DWORD pids[64];
    int n;
    WCHAR line[512];
    if (!collect_target(&t, FALSE, FALSE)) {
        append_log_direct(L"[提示] 请先填写目标 exe");
        return;
    }
    n = find_processes_by_name(t.exePath, pids, 64);
    mo_swprintf(line, 512, L"[检测] 同名进程 %d 个", n);
    append_log_direct(line);
    for (int i = 0; i < n && i < 64; i++) {
        mo_swprintf(line, 512, L"  PID %lu", pids[i]);
        append_log_direct(line);
    }
}

static void on_reset(void)
{
    TargetConfig t;
    if (!collect_target(&t, FALSE, FALSE)) {
        append_log_direct(L"[提示] 请先填写目标 exe");
        return;
    }
    app_reset_isolated(&t, ui_log_cb, g_hwnd);
}

static void on_open_isolation_dir(void)
{
    TargetConfig t;
    WCHAR root[1024];
    if (!collect_target(&t, FALSE, FALSE)) {
        append_log_direct(L"[提示] 请先填写目标 exe");
        return;
    }
    if (app_isolation_root(&t, root, 1024)) {
        mo_ensure_dir_tree(root);
        ShellExecuteW(g_hwnd, L"open", root, NULL, NULL, SW_SHOWNORMAL);
    }
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_hwnd = hwnd;
        g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        make_label(L"已保存目标", 12, 10, 200, 18);
        make_ctl(L"LISTBOX", L"", LBS_NOTIFY | WS_BORDER | WS_VSCROLL | WS_TABSTOP,
                 12, 30, 200, 470, IDC_TARGET_LIST, WS_EX_CLIENTEDGE);
        make_ctl(L"BUTTON", L"保存目标", WS_TABSTOP, 12, 508, 96, 28, IDC_BTN_SAVE, 0);
        make_ctl(L"BUTTON", L"删除目标", WS_TABSTOP, 116, 508, 96, 28, IDC_BTN_DELETE, 0);
        make_ctl(L"BUTTON", L"打开隔离目录", WS_TABSTOP, 12, 544, 200, 28, IDC_BTN_OPENDIR, 0);
        make_ctl(L"BUTTON", L"删除隔离数据", WS_TABSTOP, 12, 580, 200, 28, IDC_BTN_RESET_IFACE, 0);
        make_ctl(L"BUTTON", L"清空日志", WS_TABSTOP, 12, 616, 200, 28, IDC_BTN_CLEARLOG, 0);

        make_label(L"目标程序", 230, 10, 200, 18);
        make_ctl(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 230, 28, 530, 26, IDC_EXE, WS_EX_CLIENTEDGE);
        make_ctl(L"BUTTON", L"浏览...", WS_TABSTOP, 768, 28, 94, 26, IDC_BROWSE, 0);

        make_label(L"启动参数", 230, 60, 200, 18);
        make_ctl(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 230, 78, 632, 26, IDC_ARGS, WS_EX_CLIENTEDGE);

        make_label(L"工作目录（留空则使用 exe 所在目录）", 230, 110, 400, 18);
        make_ctl(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 230, 128, 632, 26, IDC_WORKDIR, WS_EX_CLIENTEDGE);

        make_label(L"实例数", 230, 162, 70, 18);
        make_ctl(L"EDIT", L"2", ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 230, 180, 70, 26, IDC_COUNT, WS_EX_CLIENTEDGE);
        make_label(L"启动模式", 320, 162, 100, 18);
        make_ctl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                 320, 180, 190, 160, IDC_MODE, 0);
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Race（并发启动）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Isolated（环境隔离）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Both（隔离+并发）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Inject（注入 Hook）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_SETCURSEL, MODE_RACE, 0);

        make_ctl(L"BUTTON", L"命名对象改名", BS_AUTOCHECKBOX | WS_TABSTOP,
                 230, 218, 150, 24, IDC_CHK_NAMED, 0);
        make_ctl(L"BUTTON", L"文件强模式", BS_AUTOCHECKBOX | WS_TABSTOP,
                 230, 246, 150, 24, IDC_CHK_FILESTRONG, 0);
        make_ctl(L"BUTTON", L"注册表隔离", BS_AUTOCHECKBOX | WS_TABSTOP,
                 230, 274, 150, 24, IDC_CHK_REGISTRY, 0);
        make_ctl(L"BUTTON", L"拒绝终止权限", BS_AUTOCHECKBOX | WS_TABSTOP,
                 420, 218, 160, 24, IDC_CHK_DENYTERM, 0);
        make_ctl(L"BUTTON", L"进程枚举隐藏", BS_AUTOCHECKBOX | WS_TABSTOP,
                 420, 246, 160, 24, IDC_CHK_HIDE, 0);
        make_ctl(L"BUTTON", L"窗口类名/标题", BS_AUTOCHECKBOX | WS_TABSTOP,
                 420, 274, 160, 24, IDC_CHK_WINDOW, 0);
        make_ctl(L"BUTTON", L"诊断模式", BS_AUTOCHECKBOX | WS_TABSTOP,
                 610, 218, 140, 24, IDC_CHK_DIAG, 0);

        make_label(L"强模式文件后缀（分号分隔）", 230, 300, 300, 18);
        make_ctl(L"EDIT", L".lock;.pid;.mutex", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 230, 318, 632, 26, IDC_STRONG, WS_EX_CLIENTEDGE);

        make_ctl(L"BUTTON", L"启动", BS_DEFPUSHBUTTON | WS_TABSTOP,
                 230, 356, 100, 30, IDC_BTN_START, 0);
        make_ctl(L"BUTTON", L"停止清理", WS_TABSTOP, 340, 356, 100, 30, IDC_BTN_STOP, 0);
        make_ctl(L"BUTTON", L"检测残留", WS_TABSTOP, 450, 356, 100, 30, IDC_BTN_SCAN, 0);

        make_ctl(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER,
                 230, 396, 632, 232, IDC_LOG, WS_EX_CLIENTEDGE);

        make_label(L"就绪", 12, 632, 400, 18);
        CheckDlgButton(hwnd, IDC_CHK_NAMED, BST_CHECKED);
        SetDlgItemTextW(hwnd, IDC_STATUS, L"就绪");
        if (g_app.cfg.targetCount > 0) {
            refresh_target_list(0);
        } else {
            append_log_direct(L"[提示] 选择目标 exe → 选择模式 → 启动；默认先试 Race（零注入）");
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BROWSE:
            on_browse();
            break;
        case IDC_BTN_SAVE:
            on_save_target();
            break;
        case IDC_BTN_DELETE:
            on_delete_target();
            break;
        case IDC_BTN_START:
            on_start();
            break;
        case IDC_BTN_STOP:
            app_stop_all(ui_log_cb, hwnd);
            break;
        case IDC_BTN_SCAN:
            on_scan();
            break;
        case IDC_BTN_RESET_IFACE:
            on_reset();
            break;
        case IDC_BTN_OPENDIR:
            on_open_isolation_dir();
            break;
        case IDC_BTN_CLEARLOG:
            SetDlgItemTextW(hwnd, IDC_LOG, L"");
            break;
        case IDC_TARGET_LIST:
            if (HIWORD(wParam) == LBN_SELCHANGE) {
                LRESULT sel = SendDlgItemMessageW(hwnd, IDC_TARGET_LIST, LB_GETCURSEL, 0, 0);
                if (sel != LB_ERR) {
                    refresh_target_list((int)sel);
                }
            }
            break;
        default:
            break;
        }
        return 0;

    case WM_APP_LOG:
        if (lParam) {
            append_log_direct((const WCHAR *)lParam);
            HeapFree(GetProcessHeap(), 0, (void *)lParam);
        }
        return 0;

    case WM_APP_DONE:
        g_app.launching = FALSE;
        EnableWindow(GetDlgItem(hwnd, IDC_BTN_START), TRUE);
        if (lParam) {
            LaunchReport *rep = (LaunchReport *)lParam;
            WCHAR line[256];
            mo_swprintf(line, 256, L"[完成] 成功 %d / 请求 %d", rep->succeeded, rep->requested);
            SetDlgItemTextW(hwnd, IDC_STATUS, line);
            for (int i = 0; i < rep->errorCount; i++) {
                append_log_direct(rep->errors[i]);
            }
            HeapFree(GetProcessHeap(), 0, rep);
        }
        SetForegroundWindow(hwnd);
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_app.job) {
            TerminateJobObject(g_app.job, 1);
            CloseHandle(g_app.job);
            g_app.job = NULL;
        }
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int ui_main(HINSTANCE instance, int showCmd)
{
    WNDCLASSW wc;
    RECT rc;
    HWND hwnd;
    MSG msg;

    (void)showCmd;
    g_inst = instance;
    config_load(&g_app.cfg, g_app.configPath, NULL, NULL);

    memset(&wc, 0, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"MultiOpenHostWindow";
    if (!RegisterClassW(&wc)) {
        return 1;
    }

    rc.left = 0;
    rc.top = 0;
    rc.right = 900;
    rc.bottom = 664;
    AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"MultiOpen 程序多开器 " MO_VERSION_STRING,
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
                           NULL, NULL, instance, NULL);
    if (!hwnd) {
        return 1;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
