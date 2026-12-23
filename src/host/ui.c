/*
 * MultiOpen GUI (simplified).
 *
 * One screen, one action: pick the target executable, set how many instances,
 * press "启动多开". The GUI defaults to the Inject + namedObjects combination,
 * which is what single-instance programs like Weixin need. All other knobs
 * (mode, hooks, arguments, working directory, strong suffixes, diagnostics)
 * live in an "高级设置" panel that is hidden by default.
 *
 * Configuration is saved automatically per executable; there is no target
 * manager in the window anymore.
 */
#include "app.h"
#include <commdlg.h>
#include <stdio.h>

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
#define IDC_LOG            1027
#define IDC_STATUS         1029
#define IDC_BTN_ADV        1030
#define IDC_ADV_HINT       1031
#define IDC_SUMMARY        1032

#define WM_APP_LOG  (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

#define UI_CLIENT_W 560
#define UI_SIMPLE_H 396
#define UI_EXPANDED_H 616

static HWND g_hwnd;
static HINSTANCE g_inst;
static HFONT g_font;
static BOOL g_advanced;
static HWND g_advCtl[24];
static int g_advCount;

typedef struct _WorkCtx {
    HWND hwnd;
    TargetConfig target;
    int count;
} WorkCtx;

static const WCHAR *kDefaultSuffixes = L".lock;.pid;.mutex";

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

static HWND make_adv(const WCHAR *cls, const WCHAR *text, DWORD style, int x, int y, int w, int h,
                     int id, DWORD exStyle)
{
    HWND ctl = make_ctl(cls, text, style, x, y, w, h, id, exStyle);
    if (ctl) {
        ShowWindow(ctl, SW_HIDE);
        if (g_advCount < (int)(sizeof(g_advCtl) / sizeof(g_advCtl[0]))) {
            g_advCtl[g_advCount++] = ctl;
        }
    }
    return ctl;
}

static void make_label(const WCHAR *text, int x, int y, int w, int h)
{
    make_ctl(L"STATIC", text, SS_LEFT, x, y, w, h, 0, 0);
}

static void make_adv_label(const WCHAR *text, int x, int y, int w, int h)
{
    make_adv(L"STATIC", text, SS_LEFT, x, y, w, h, 0, 0);
}

static void layout_window(void)
{
    HWND log = GetDlgItem(g_hwnd, IDC_LOG);
    RECT rc;
    int clientH = g_advanced ? UI_EXPANDED_H : UI_SIMPLE_H;
    int logY = g_advanced ? 380 : 146;
    int logH = g_advanced ? 220 : 230;

    MoveWindow(log, 16, logY, UI_CLIENT_W - 32, logH, TRUE);
    rc.left = 0;
    rc.top = 0;
    rc.right = UI_CLIENT_W;
    rc.bottom = clientH;
    AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
    SetWindowPos(g_hwnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void ui_set_defaults(void)
{
    SetDlgItemTextW(g_hwnd, IDC_ARGS, L"");
    SetDlgItemTextW(g_hwnd, IDC_WORKDIR, L"");
    SetDlgItemTextW(g_hwnd, IDC_COUNT, L"2");
    SendDlgItemMessageW(g_hwnd, IDC_MODE, CB_SETCURSEL, MODE_INJECT, 0);
    CheckDlgButton(g_hwnd, IDC_CHK_NAMED, BST_CHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_FILESTRONG, BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_REGISTRY, BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_DENYTERM, BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_HIDE, BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_WINDOW, BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_DIAG, BST_UNCHECKED);
    SetDlgItemTextW(g_hwnd, IDC_STRONG, kDefaultSuffixes);
}

static void ui_fill_from_target(const TargetConfig *t)
{
    WCHAR num[16];
    SetDlgItemTextW(g_hwnd, IDC_EXE, t->exePath);
    SetDlgItemTextW(g_hwnd, IDC_ARGS, t->args);
    SetDlgItemTextW(g_hwnd, IDC_WORKDIR, t->workDir);
    mo_swprintf(num, 16, L"%d", t->count > 0 ? t->count : 2);
    SetDlgItemTextW(g_hwnd, IDC_COUNT, num);
    SendDlgItemMessageW(g_hwnd, IDC_MODE, CB_SETCURSEL, (WPARAM)t->mode, 0);
    CheckDlgButton(g_hwnd, IDC_CHK_NAMED, t->hooks.namedObjects ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_FILESTRONG, t->hooks.fileStrongMode ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_REGISTRY, t->hooks.registry ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_DENYTERM, t->hooks.denyTerminate ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_HIDE, t->hooks.hideFromEnum ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_WINDOW, t->hooks.windowHook ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, IDC_CHK_DIAG, t->diag ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(g_hwnd, IDC_STRONG,
                    t->hooks.strongSuffixes[0] ? t->hooks.strongSuffixes : kDefaultSuffixes);
}

static const TargetConfig *find_saved_target(const WCHAR *exePath)
{
    for (int i = g_app.cfg.targetCount - 1; i >= 0; i--) {
        if (_wcsicmp(g_app.cfg.targets[i].exePath, exePath) == 0) {
            return &g_app.cfg.targets[i];
        }
    }
    return NULL;
}

static void load_saved_for_exe(const WCHAR *exePath)
{
    const TargetConfig *saved = find_saved_target(exePath);
    if (saved) {
        ui_fill_from_target(saved);
    } else {
        ui_set_defaults();
        SetDlgItemTextW(g_hwnd, IDC_EXE, exePath);
    }
}

static BOOL collect_target(TargetConfig *t, BOOL complain)
{
    WCHAR exe[1024];
    WCHAR args[2048];
    WCHAR dir[1024];
    WCHAR cnt[32];
    WCHAR strong[256];
    DWORD count = 2;
    LRESULT sel;
    const TargetConfig *saved;

    GetDlgItemTextW(g_hwnd, IDC_EXE, exe, 1024);
    GetDlgItemTextW(g_hwnd, IDC_ARGS, args, 2048);
    GetDlgItemTextW(g_hwnd, IDC_WORKDIR, dir, 1024);
    GetDlgItemTextW(g_hwnd, IDC_COUNT, cnt, 32);
    GetDlgItemTextW(g_hwnd, IDC_STRONG, strong, 256);
    mo_trim(exe);

    if (!exe[0]) {
        if (complain) {
            append_log_direct(L"[提示] 请先选择要打开的 exe");
        }
        return FALSE;
    }
    if (!mo_file_exists(exe)) {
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
    saved = find_saved_target(exe);
    if (saved) {
        wcsncpy(t->name, saved->name, 127);
        t->name[127] = 0;
    }
    wcsncpy(t->args, args, 2047);
    t->args[2047] = 0;
    if (dir[0]) {
        wcsncpy(t->workDir, dir, 1023);
        t->workDir[1023] = 0;
    }
    t->count = (int)count;
    sel = SendDlgItemMessageW(g_hwnd, IDC_MODE, CB_GETCURSEL, 0, 0);
    t->mode = (sel == CB_ERR || sel >= MODE_COUNT) ? MODE_INJECT : (LaunchMode)sel;
    t->hooks.namedObjects = IsDlgButtonChecked(g_hwnd, IDC_CHK_NAMED) == BST_CHECKED;
    t->hooks.fileStrongMode = IsDlgButtonChecked(g_hwnd, IDC_CHK_FILESTRONG) == BST_CHECKED;
    t->hooks.registry = IsDlgButtonChecked(g_hwnd, IDC_CHK_REGISTRY) == BST_CHECKED;
    t->hooks.denyTerminate = IsDlgButtonChecked(g_hwnd, IDC_CHK_DENYTERM) == BST_CHECKED;
    t->hooks.hideFromEnum = IsDlgButtonChecked(g_hwnd, IDC_CHK_HIDE) == BST_CHECKED;
    t->hooks.windowHook = IsDlgButtonChecked(g_hwnd, IDC_CHK_WINDOW) == BST_CHECKED;
    t->diag = IsDlgButtonChecked(g_hwnd, IDC_CHK_DIAG) == BST_CHECKED;
    wcsncpy(t->hooks.strongSuffixes, strong, 255);
    t->hooks.strongSuffixes[255] = 0;
    if (!t->hooks.strongSuffixes[0]) {
        wcsncpy(t->hooks.strongSuffixes, kDefaultSuffixes, 255);
        t->hooks.strongSuffixes[255] = 0;
    }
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
    ofn.lpstrTitle = L"选择程序";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    ofn.lpstrDefExt = L"exe";
    if (!GetOpenFileNameW(&ofn)) {
        return;
    }
    load_saved_for_exe(file);
}

static void on_start(void)
{
    TargetConfig t;
    WorkCtx *w;
    HANDLE thread;

    if (g_app.launching) {
        return;
    }
    if (!collect_target(&t, TRUE)) {
        return;
    }
    config_upsert(&g_app.cfg, &t);
    config_save(&g_app.cfg, g_app.configPath, ui_log_cb, g_hwnd);

    w = (WorkCtx *)HeapAlloc(GetProcessHeap(), 0, sizeof(WorkCtx));
    if (!w) {
        return;
    }
    w->hwnd = g_hwnd;
    w->target = t;
    w->count = t.count;
    g_app.launching = TRUE;
    EnableWindow(GetDlgItem(g_hwnd, IDC_BTN_START), FALSE);
    SetDlgItemTextW(g_hwnd, IDC_STATUS, L"正在启动，请稍候...");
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

static void update_summary(void)
{
    WCHAR buf[256];
    size_t len = 0;
    LRESULT sel = SendDlgItemMessageW(g_hwnd, IDC_MODE, CB_GETCURSEL, 0, 0);
    const WCHAR *mode = L"Inject";
    BOOL any = FALSE;
    const WCHAR *tails[] = {
        L"命名对象改名", L"文件强模式", L"注册表隔离",
        L"拒绝终止权限", L"进程枚举隐藏", L"窗口类名/标题"
    };
    static const int ids[] = {
        IDC_CHK_NAMED, IDC_CHK_FILESTRONG, IDC_CHK_REGISTRY,
        IDC_CHK_DENYTERM, IDC_CHK_HIDE, IDC_CHK_WINDOW
    };

    if (sel == MODE_RACE) mode = L"Race";
    else if (sel == MODE_ISOLATED) mode = L"Isolated";
    else if (sel == MODE_BOTH) mode = L"Both";

    len += (size_t)mo_swprintf(buf + len, 256 - len, L"当前：%ls", mode);
    for (int i = 0; i < 6 && len < 250; i++) {
        if (IsDlgButtonChecked(g_hwnd, ids[i]) == BST_CHECKED) {
            len += (size_t)mo_swprintf(buf + len, 256 - len, L" · %ls", tails[i]);
            any = TRUE;
        }
    }
    if (!any && len < 250) {
        len += (size_t)mo_swprintf(buf + len, 256 - len, L" · 无 Hook");
    }
    if (len < 240 && IsDlgButtonChecked(g_hwnd, IDC_CHK_DIAG) == BST_CHECKED) {
        mo_swprintf(buf + len, 256 - len, L" · 诊断");
    }
    SetDlgItemTextW(g_hwnd, IDC_SUMMARY, buf);
}

static void toggle_advanced(void)
{
    g_advanced = !g_advanced;
    for (int i = 0; i < g_advCount; i++) {
        ShowWindow(g_advCtl[i], g_advanced ? SW_SHOW : SW_HIDE);
    }
    SetDlgItemTextW(g_hwnd, IDC_BTN_ADV, g_advanced ? L"收起高级设置 ▲" : L"高级设置 ▼");
    layout_window();
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_hwnd = hwnd;
        g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        g_advanced = FALSE;
        g_advCount = 0;

        make_label(L"目标程序", 16, 14, 200, 18);
        make_ctl(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 16, 32, UI_CLIENT_W - 128, 28, IDC_EXE, WS_EX_CLIENTEDGE);
        make_ctl(L"BUTTON", L"浏览...", WS_TABSTOP, UI_CLIENT_W - 104, 32, 88, 28, IDC_BROWSE, 0);

        make_label(L"实例数", 16, 74, 50, 18);
        make_ctl(L"EDIT", L"2", ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 68, 68, 50, 28, IDC_COUNT, WS_EX_CLIENTEDGE);
        make_ctl(L"BUTTON", L"启动多开", BS_DEFPUSHBUTTON | WS_TABSTOP,
                 132, 66, 148, 32, IDC_BTN_START, 0);
        make_ctl(L"BUTTON", L"全部关闭", WS_TABSTOP, 288, 66, 96, 32, IDC_BTN_STOP, 0);
        make_ctl(L"BUTTON", L"高级设置 ▼", WS_TABSTOP, 392, 66, 152, 32, IDC_BTN_ADV, 0);

        make_label(L"就绪", 16, 104, UI_CLIENT_W - 32, 18);
        SetDlgItemTextW(hwnd, IDC_STATUS, L"就绪");
        make_ctl(L"STATIC", L"", SS_LEFT, 16, 122, UI_CLIENT_W - 32, 18, IDC_SUMMARY, 0);

        make_ctl(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER,
                 16, 146, UI_CLIENT_W - 32, 230, IDC_LOG, WS_EX_CLIENTEDGE);

        /* ---- advanced panel (hidden by default) ---- */
        make_adv_label(L"模式", 16, 128, 50, 18);
        make_adv(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                 72, 124, 200, 160, IDC_MODE, 0);
        /* Index order must match enum LaunchMode. */
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Race（并发启动）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Isolated（仅隔离目录）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Both（隔离+并发）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_ADDSTRING, 0, (LPARAM)L"Inject（推荐）");
        SendDlgItemMessageW(hwnd, IDC_MODE, CB_SETCURSEL, MODE_INJECT, 0);
        make_adv(L"BUTTON", L"诊断模式", BS_AUTOCHECKBOX | WS_TABSTOP,
                 292, 126, 120, 24, IDC_CHK_DIAG, 0);

        make_adv_label(L"启动参数", 16, 160, 60, 18);
        make_adv(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 72, 174, UI_CLIENT_W - 88, 26, IDC_ARGS, WS_EX_CLIENTEDGE);
        make_adv_label(L"工作目录", 16, 208, 60, 18);
        make_adv(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 72, 222, UI_CLIENT_W - 88, 26, IDC_WORKDIR, WS_EX_CLIENTEDGE);

        make_adv(L"BUTTON", L"命名对象改名", BS_AUTOCHECKBOX | WS_TABSTOP,
                 16, 260, 150, 24, IDC_CHK_NAMED, 0);
        make_adv(L"BUTTON", L"文件强模式", BS_AUTOCHECKBOX | WS_TABSTOP,
                 176, 260, 140, 24, IDC_CHK_FILESTRONG, 0);
        make_adv(L"BUTTON", L"注册表隔离", BS_AUTOCHECKBOX | WS_TABSTOP,
                 324, 260, 110, 24, IDC_CHK_REGISTRY, 0);
        make_adv(L"BUTTON", L"拒绝终止权限", BS_AUTOCHECKBOX | WS_TABSTOP,
                 444, 260, 120, 24, IDC_CHK_DENYTERM, 0);
        make_adv(L"BUTTON", L"进程枚举隐藏", BS_AUTOCHECKBOX | WS_TABSTOP,
                 16, 288, 150, 24, IDC_CHK_HIDE, 0);
        make_adv(L"BUTTON", L"窗口类名/标题", BS_AUTOCHECKBOX | WS_TABSTOP,
                 176, 288, 140, 24, IDC_CHK_WINDOW, 0);
        make_adv_label(L"强模式后缀", 324, 292, 76, 18);
        make_adv(L"EDIT", L".lock;.pid;.mutex", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 402, 284, UI_CLIENT_W - 418, 26, IDC_STRONG, WS_EX_CLIENTEDGE);

        make_adv_label(L"默认 Inject + 命名对象改名 即可多开微信等程序；其余开关按需调整。",
                       16, 326, UI_CLIENT_W - 32, 36);

        SendDlgItemMessageW(hwnd, IDC_MODE, CB_SETCURSEL, MODE_INJECT, 0);
        CheckDlgButton(hwnd, IDC_CHK_NAMED, BST_CHECKED);
        SetDlgItemTextW(hwnd, IDC_STRONG, kDefaultSuffixes);

        if (g_app.cfg.targetCount > 0) {
            ui_fill_from_target(&g_app.cfg.targets[g_app.cfg.targetCount - 1]);
        }
        update_summary();
        layout_window();
        append_log_direct(L"[提示] 选好程序后点「启动多开」；实际生效的模式与 Hook 见上方「当前：」一行。");
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BROWSE:
            on_browse();
            break;
        case IDC_BTN_START:
            on_start();
            break;
        case IDC_BTN_STOP:
            app_stop_all(ui_log_cb, hwnd);
            break;
        case IDC_BTN_ADV:
            toggle_advanced();
            break;
        default:
            break;
        }
        update_summary();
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
            WCHAR line[128];
            mo_swprintf(line, 128, L"完成：成功 %d / 共 %d 个实例", rep->succeeded, rep->requested);
            SetDlgItemTextW(hwnd, IDC_STATUS, line);
            if (rep->succeeded == 0) {
                WCHAR msg[512];
                mo_swprintf(msg, 512, L"启动失败（成功 0 / 共 %d 个实例）。\n%s\n\n详情见日志。",
                            rep->requested, rep->errorCount > 0 ? rep->errors[0] : L"");
                MessageBoxW(hwnd, msg, L"程序多开", MB_ICONWARNING | MB_OK);
            } else if (rep->mode != MODE_INJECT && rep->failed > 0) {
                MessageBoxW(hwnd,
                            L"当前使用的高级模式不注入 Hook，只改数据目录或并发启动，无法解除命名对象/窗口等单实例限制。\n\n请到「高级设置」把模式改为 Inject（推荐），并保持「命名对象改名」勾选。",
                            L"程序多开", MB_ICONINFORMATION | MB_OK);
            }
            HeapFree(GetProcessHeap(), 0, rep);
        } else {
            SetDlgItemTextW(hwnd, IDC_STATUS, L"启动失败");
        }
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
    if (g_app.cfg.targetCount > 0 && g_app.cfg.version < 2) {
        /* Persist the one-time migration to Inject so it is not repeated. */
        config_save(&g_app.cfg, g_app.configPath, NULL, NULL);
    }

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
    rc.right = UI_CLIENT_W;
    rc.bottom = UI_SIMPLE_H;
    AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"程序多开 " MO_VERSION_STRING,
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
