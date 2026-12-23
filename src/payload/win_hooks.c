/*
 * user32 window hooks.
 *
 * Class names registered through RegisterClass(Ex) are remembered with their
 * suffixed form ("_G<group>") and CreateWindowEx uses that suffixed name only
 * for classes we actually renamed. System classes such as "Button" or
 * "Static" are therefore never touched.
 *
 * Window titles of top-level windows get the suffix as well (child control
 * text is left alone so UI captions stay readable). FindWindow/FindWindowEx
 * additionally filter out windows owned by other processes and retry with the
 * suffixed class/title so a process can still find its own renamed window.
 */
#include "payload.h"

typedef HWND (WINAPI *PFN_FindWindowW)(LPCWSTR, LPCWSTR);
typedef HWND (WINAPI *PFN_FindWindowA)(LPCSTR, LPCSTR);
typedef HWND (WINAPI *PFN_FindWindowExW)(HWND, HWND, LPCWSTR, LPCWSTR);
typedef HWND (WINAPI *PFN_FindWindowExA)(HWND, HWND, LPCSTR, LPCSTR);
typedef HWND (WINAPI *PFN_CreateWindowExW)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int,
                                           HWND, HMENU, HINSTANCE, LPVOID);
typedef HWND (WINAPI *PFN_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int,
                                           HWND, HMENU, HINSTANCE, LPVOID);
typedef ATOM (WINAPI *PFN_RegisterClassExW)(const WNDCLASSEXW *);
typedef ATOM (WINAPI *PFN_RegisterClassExA)(const WNDCLASSEXA *);
typedef ATOM (WINAPI *PFN_RegisterClassW)(const WNDCLASSW *);
typedef ATOM (WINAPI *PFN_RegisterClassA)(const WNDCLASSA *);

static PFN_FindWindowW real_FindWindowW;
static PFN_FindWindowA real_FindWindowA;
static PFN_FindWindowExW real_FindWindowExW;
static PFN_FindWindowExA real_FindWindowExA;
static PFN_CreateWindowExW real_CreateWindowExW;
static PFN_CreateWindowExA real_CreateWindowExA;
static PFN_RegisterClassExW real_RegisterClassExW;
static PFN_RegisterClassExA real_RegisterClassExA;
static PFN_RegisterClassW real_RegisterClassW;
static PFN_RegisterClassA real_RegisterClassA;

#define MO_MAX_WINCLASSES 64
#define MO_WINCLASS_CHARS 128

typedef struct _MO_WINCLASS {
    WCHAR orig[MO_WINCLASS_CHARS];
    WCHAR suffixed[MO_WINCLASS_CHARS + 40];
} MO_WINCLASS;

static MO_WINCLASS g_winclasses[MO_MAX_WINCLASSES];
static volatile LONG g_winclassCount;
static volatile LONG g_winclassLock;

static void winclass_lock(void)
{
    while (InterlockedCompareExchange(&g_winclassLock, 1, 0) != 0) {
        Sleep(0);
    }
}

static void winclass_unlock(void)
{
    InterlockedExchange(&g_winclassLock, 0);
}

static void remember_class(const WCHAR *orig, const WCHAR *suffixed)
{
    LONG n;
    if (!orig || !suffixed) {
        return;
    }
    winclass_lock();
    n = InterlockedCompareExchange(&g_winclassCount, 0, 0);
    for (LONG i = 0; i < n; i++) {
        if (mo_wcsicmp(g_winclasses[i].orig, orig) == 0) {
            winclass_unlock();
            return;
        }
    }
    if (n < MO_MAX_WINCLASSES) {
        mo_strcpy(g_winclasses[n].orig, orig, MO_WINCLASS_CHARS);
        mo_strcpy(g_winclasses[n].suffixed, suffixed, MO_WINCLASS_CHARS + 40);
        InterlockedExchange(&g_winclassCount, n + 1);
    }
    winclass_unlock();
}

static BOOL lookup_suffixed_class(const WCHAR *orig, WCHAR *out, size_t outChars)
{
    LONG n;
    BOOL found = FALSE;
    if (!orig) {
        return FALSE;
    }
    winclass_lock();
    n = InterlockedCompareExchange(&g_winclassCount, 0, 0);
    for (LONG i = 0; i < n; i++) {
        if (mo_wcsicmp(g_winclasses[i].orig, orig) == 0) {
            mo_strcpy(out, g_winclasses[i].suffixed, outChars);
            found = TRUE;
            break;
        }
    }
    winclass_unlock();
    return found;
}

static BOOL append_w(const WCHAR *src, WCHAR *dst, size_t dstChars)
{
    size_t len;
    size_t sufLen;
    size_t i;

    if (!src || !g_mo.suffix[0]) {
        return FALSE;
    }
    len = mo_wcslen(src);
    sufLen = mo_wcslen(g_mo.suffix);
    if (len == 0 || len + sufLen + 1 > dstChars) {
        return FALSE;
    }
    for (i = 0; i < len; i++) {
        dst[i] = src[i];
    }
    for (i = 0; i < sufLen; i++) {
        dst[len + i] = g_mo.suffix[i];
    }
    dst[len + sufLen] = 0;
    return TRUE;
}

static BOOL suffix_to_ansi(char *dst, size_t dstChars)
{
    int n;
    if (!g_mo.suffix[0] || dstChars == 0) {
        return FALSE;
    }
    n = WideCharToMultiByte(CP_ACP, 0, g_mo.suffix, -1, dst, (int)dstChars, NULL, NULL);
    return n > 0;
}

static BOOL append_a(const char *src, char *dst, size_t dstChars)
{
    char suf[128];
    size_t len;
    size_t sufLen;
    size_t i;

    if (!src || !src[0] || !suffix_to_ansi(suf, sizeof(suf))) {
        return FALSE;
    }
    len = 0;
    while (src[len]) {
        len++;
    }
    sufLen = 0;
    while (suf[sufLen]) {
        sufLen++;
    }
    if (len + sufLen + 1 > dstChars) {
        return FALSE;
    }
    for (i = 0; i < len; i++) {
        dst[i] = src[i];
    }
    for (i = 0; i < sufLen; i++) {
        dst[len + i] = suf[i];
    }
    dst[len + sufLen] = 0;
    return TRUE;
}

static void ansi_to_wide(const char *src, WCHAR *dst, size_t dstChars)
{
    if (!dst || dstChars == 0) {
        return;
    }
    dst[0] = 0;
    if (src) {
        MultiByteToWideChar(CP_ACP, 0, src, -1, dst, (int)dstChars);
    }
}

static BOOL wide_to_ansi(const WCHAR *src, char *dst, size_t dstChars)
{
    if (!src || !dst || dstChars == 0) {
        return FALSE;
    }
    return WideCharToMultiByte(CP_ACP, 0, src, -1, dst, (int)dstChars, NULL, NULL) > 0;
}

static BOOL is_class_string_w(LPCWSTR cls)
{
    return cls != NULL && (((ULONG_PTR)cls >> 16) != 0);
}

static BOOL is_class_string_a(LPCSTR cls)
{
    return cls != NULL && (((ULONG_PTR)cls >> 16) != 0);
}

static BOOL window_is_ours(HWND hwnd)
{
    DWORD pid = 0;
    WCHAR buf[256];
    if (!hwnd) {
        return FALSE;
    }
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) {
        return TRUE;
    }
    /* Windows of our injected children carry the same group suffix. */
    if (GetClassNameW(hwnd, buf, 256) > 0 && mo_ends_with_suffix(buf)) {
        return TRUE;
    }
    if (GetWindowTextW(hwnd, buf, 256) > 0 && mo_ends_with_suffix(buf)) {
        return TRUE;
    }
    return mo_is_child_pid(pid);
}

static void diag_record_a(ULONG hookId, const char *name)
{
    WCHAR wname[MO_DIAG_NAME_CHARS];
    if (name && MultiByteToWideChar(CP_ACP, 0, name, -1, wname, MO_DIAG_NAME_CHARS) > 0) {
        mo_diag_record(hookId, wname, 0);
    } else {
        mo_diag_record(hookId, NULL, 0);
    }
}

/* ---- FindWindow / FindWindowEx ---- */

static HWND WINAPI hook_FindWindowW(LPCWSTR cls, LPCWSTR title)
{
    WCHAR clsBuf[MO_MAX_WNAME];
    WCHAR titleBuf[MO_MAX_WNAME];
    LPCWSTR scls = cls;
    LPCWSTR stitle = title;
    HWND h;

    h = real_FindWindowW(cls, title);
    if (h && window_is_ours(h)) {
        return h;
    }
    if (is_class_string_w(cls) && lookup_suffixed_class(cls, clsBuf, MO_MAX_WNAME)) {
        scls = clsBuf;
    }
    if (title && title[0] && append_w(title, titleBuf, MO_MAX_WNAME)) {
        stitle = titleBuf;
    }
    if (scls != cls || stitle != title) {
        h = real_FindWindowW(scls, stitle);
        if (h && window_is_ours(h)) {
            return h;
        }
    }
    return NULL;
}

static HWND WINAPI hook_FindWindowA(LPCSTR cls, LPCSTR title)
{
    char clsBuf[MO_MAX_WNAME];
    char titleBuf[MO_MAX_WNAME];
    LPCSTR scls = cls;
    LPCSTR stitle = title;
    WCHAR wcls[MO_WINCLASS_CHARS];
    WCHAR wsuf[MO_MAX_WNAME];
    HWND h;

    h = real_FindWindowA(cls, title);
    if (h && window_is_ours(h)) {
        return h;
    }
    if (is_class_string_a(cls)) {
        ansi_to_wide(cls, wcls, MO_WINCLASS_CHARS);
        if (lookup_suffixed_class(wcls, wsuf, MO_MAX_WNAME) && wide_to_ansi(wsuf, clsBuf, sizeof(clsBuf))) {
            scls = clsBuf;
        }
    }
    if (title && title[0] && append_a(title, titleBuf, sizeof(titleBuf))) {
        stitle = titleBuf;
    }
    if (scls != cls || stitle != title) {
        h = real_FindWindowA(scls, stitle);
        if (h && window_is_ours(h)) {
            return h;
        }
    }
    return NULL;
}

static HWND WINAPI hook_FindWindowExW(HWND parent, HWND after, LPCWSTR cls, LPCWSTR title)
{
    WCHAR clsBuf[MO_MAX_WNAME];
    WCHAR titleBuf[MO_MAX_WNAME];
    LPCWSTR scls = cls;
    LPCWSTR stitle = title;
    HWND h;

    h = real_FindWindowExW(parent, after, cls, title);
    if (h && window_is_ours(h)) {
        return h;
    }
    if (is_class_string_w(cls) && lookup_suffixed_class(cls, clsBuf, MO_MAX_WNAME)) {
        scls = clsBuf;
    }
    if (title && title[0] && append_w(title, titleBuf, MO_MAX_WNAME)) {
        stitle = titleBuf;
    }
    if (scls != cls || stitle != title) {
        h = real_FindWindowExW(parent, after, scls, stitle);
        if (h && window_is_ours(h)) {
            return h;
        }
    }
    return NULL;
}

static HWND WINAPI hook_FindWindowExA(HWND parent, HWND after, LPCSTR cls, LPCSTR title)
{
    char clsBuf[MO_MAX_WNAME];
    char titleBuf[MO_MAX_WNAME];
    LPCSTR scls = cls;
    LPCSTR stitle = title;
    WCHAR wcls[MO_WINCLASS_CHARS];
    WCHAR wsuf[MO_MAX_WNAME];
    HWND h;

    h = real_FindWindowExA(parent, after, cls, title);
    if (h && window_is_ours(h)) {
        return h;
    }
    if (is_class_string_a(cls)) {
        ansi_to_wide(cls, wcls, MO_WINCLASS_CHARS);
        if (lookup_suffixed_class(wcls, wsuf, MO_MAX_WNAME) && wide_to_ansi(wsuf, clsBuf, sizeof(clsBuf))) {
            scls = clsBuf;
        }
    }
    if (title && title[0] && append_a(title, titleBuf, sizeof(titleBuf))) {
        stitle = titleBuf;
    }
    if (scls != cls || stitle != title) {
        h = real_FindWindowExA(parent, after, scls, stitle);
        if (h && window_is_ours(h)) {
            return h;
        }
    }
    return NULL;
}

/* ---- CreateWindowEx ---- */

static HWND WINAPI hook_CreateWindowExW(DWORD exStyle, LPCWSTR cls, LPCWSTR title, DWORD style,
                                        int x, int y, int width, int height, HWND parent,
                                        HMENU menu, HINSTANCE instance, LPVOID param)
{
    WCHAR clsBuf[MO_MAX_WNAME];
    WCHAR titleBuf[MO_MAX_WNAME];
    LPCWSTR scls = cls;
    LPCWSTR stitle = title;
    HWND hwnd;

    if (is_class_string_w(cls) && lookup_suffixed_class(cls, clsBuf, MO_MAX_WNAME)) {
        scls = clsBuf;
    }
    /* Only touch top-level window captions; child controls keep their text. */
    if (title && title[0] && (style & WS_CHILD) == 0 && append_w(title, titleBuf, MO_MAX_WNAME)) {
        stitle = titleBuf;
    }
    hwnd = real_CreateWindowExW(exStyle, scls, stitle, style, x, y, width, height, parent,
                                menu, instance, param);
    if (title || cls) {
        mo_diag_record(MO_HOOKID_CREATE_WINDOW_EX_W, title ? title : cls, 0);
    }
    return hwnd;
}

static HWND WINAPI hook_CreateWindowExA(DWORD exStyle, LPCSTR cls, LPCSTR title, DWORD style,
                                        int x, int y, int width, int height, HWND parent,
                                        HMENU menu, HINSTANCE instance, LPVOID param)
{
    char clsBuf[MO_MAX_WNAME];
    char titleBuf[MO_MAX_WNAME];
    LPCSTR scls = cls;
    LPCSTR stitle = title;
    WCHAR wcls[MO_WINCLASS_CHARS];
    WCHAR wsuf[MO_MAX_WNAME];
    HWND hwnd;

    if (is_class_string_a(cls)) {
        ansi_to_wide(cls, wcls, MO_WINCLASS_CHARS);
        if (lookup_suffixed_class(wcls, wsuf, MO_MAX_WNAME) && wide_to_ansi(wsuf, clsBuf, sizeof(clsBuf))) {
            scls = clsBuf;
        }
    }
    if (title && title[0] && (style & WS_CHILD) == 0 && append_a(title, titleBuf, sizeof(titleBuf))) {
        stitle = titleBuf;
    }
    hwnd = real_CreateWindowExA(exStyle, scls, stitle, style, x, y, width, height, parent,
                                menu, instance, param);
    if (title || cls) {
        diag_record_a(MO_HOOKID_CREATE_WINDOW_EX_A, title ? title : cls);
    }
    return hwnd;
}

/* ---- RegisterClass(Ex) ---- */

static ATOM WINAPI hook_RegisterClassExW(const WNDCLASSEXW *wc)
{
    WNDCLASSEXW copy;
    WCHAR buf[MO_MAX_WNAME];
    if (wc && is_class_string_w(wc->lpszClassName) &&
        append_w(wc->lpszClassName, buf, MO_MAX_WNAME)) {
        remember_class(wc->lpszClassName, buf);
        copy = *wc;
        copy.lpszClassName = buf;
        mo_diag_record(MO_HOOKID_REGISTER_CLASS_EX_W, wc->lpszClassName, 0);
        return real_RegisterClassExW(&copy);
    }
    return real_RegisterClassExW(wc);
}

static ATOM WINAPI hook_RegisterClassExA(const WNDCLASSEXA *wc)
{
    WNDCLASSEXA copy;
    char buf[MO_MAX_WNAME];
    WCHAR wcls[MO_WINCLASS_CHARS];
    WCHAR wsuf[MO_MAX_WNAME];
    if (wc && is_class_string_a(wc->lpszClassName)) {
        ansi_to_wide(wc->lpszClassName, wcls, MO_WINCLASS_CHARS);
        if (append_w(wcls, wsuf, MO_MAX_WNAME) && wide_to_ansi(wsuf, buf, sizeof(buf))) {
            remember_class(wcls, wsuf);
            copy = *wc;
            copy.lpszClassName = buf;
            diag_record_a(MO_HOOKID_REGISTER_CLASS_EX_A, wc->lpszClassName);
            return real_RegisterClassExA(&copy);
        }
    }
    return real_RegisterClassExA(wc);
}

static ATOM WINAPI hook_RegisterClassW(const WNDCLASSW *wc)
{
    WNDCLASSW copy;
    WCHAR buf[MO_MAX_WNAME];
    if (wc && is_class_string_w(wc->lpszClassName) &&
        append_w(wc->lpszClassName, buf, MO_MAX_WNAME)) {
        remember_class(wc->lpszClassName, buf);
        copy = *wc;
        copy.lpszClassName = buf;
        return real_RegisterClassW(&copy);
    }
    return real_RegisterClassW(wc);
}

static ATOM WINAPI hook_RegisterClassA(const WNDCLASSA *wc)
{
    WNDCLASSA copy;
    char buf[MO_MAX_WNAME];
    WCHAR wcls[MO_WINCLASS_CHARS];
    WCHAR wsuf[MO_MAX_WNAME];
    if (wc && is_class_string_a(wc->lpszClassName)) {
        ansi_to_wide(wc->lpszClassName, wcls, MO_WINCLASS_CHARS);
        if (append_w(wcls, wsuf, MO_MAX_WNAME) && wide_to_ansi(wsuf, buf, sizeof(buf))) {
            remember_class(wcls, wsuf);
            copy = *wc;
            copy.lpszClassName = buf;
            return real_RegisterClassA(&copy);
        }
    }
    return real_RegisterClassA(wc);
}

BOOL mo_install_win_hooks(void)
{
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) {
        user32 = LoadLibraryW(L"user32.dll");
    }
    if (!user32) {
        return FALSE;
    }
    mo_hook_install((void **)&real_FindWindowW, (LPVOID)hook_FindWindowW, user32, "FindWindowW");
    mo_hook_install((void **)&real_FindWindowA, (LPVOID)hook_FindWindowA, user32, "FindWindowA");
    mo_hook_install((void **)&real_FindWindowExW, (LPVOID)hook_FindWindowExW, user32, "FindWindowExW");
    mo_hook_install((void **)&real_FindWindowExA, (LPVOID)hook_FindWindowExA, user32, "FindWindowExA");
    mo_hook_install((void **)&real_CreateWindowExW, (LPVOID)hook_CreateWindowExW, user32, "CreateWindowExW");
    mo_hook_install((void **)&real_CreateWindowExA, (LPVOID)hook_CreateWindowExA, user32, "CreateWindowExA");
    mo_hook_install((void **)&real_RegisterClassExW, (LPVOID)hook_RegisterClassExW, user32, "RegisterClassExW");
    mo_hook_install((void **)&real_RegisterClassExA, (LPVOID)hook_RegisterClassExA, user32, "RegisterClassExA");
    mo_hook_install((void **)&real_RegisterClassW, (LPVOID)hook_RegisterClassW, user32, "RegisterClassW");
    mo_hook_install((void **)&real_RegisterClassA, (LPVOID)hook_RegisterClassA, user32, "RegisterClassA");
    return TRUE;
}
