/*
 * Host utility helpers: path handling, directory creation/deletion and small
 * parsing routines. All strings are UTF-16.
 */
#include "app.h"
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

int mo_swprintf(WCHAR *buf, size_t count, const WCHAR *fmt, ...)
{
    va_list ap;
    int r;
    if (!buf || count == 0) {
        return -1;
    }
    va_start(ap, fmt);
    r = _vsnwprintf(buf, count - 1, fmt, ap);
    va_end(ap);
    buf[count - 1] = 0;
    return r;
}

void mo_format_u32(ULONG value, WCHAR *buf, size_t bufChars)
{
    WCHAR tmp[16];
    size_t n = 0;
    if (bufChars == 0) {
        return;
    }
    if (value == 0) {
        buf[0] = L'0';
        buf[1] = 0;
        return;
    }
    while (value && n < 15) {
        tmp[n++] = (WCHAR)(L'0' + (value % 10));
        value /= 10;
    }
    if (n >= bufChars) {
        n = bufChars - 1;
    }
    for (size_t i = 0; i < n; i++) {
        buf[i] = tmp[n - 1 - i];
    }
    buf[n] = 0;
}

const WCHAR *mo_path_basename(const WCHAR *path)
{
    const WCHAR *base = path;
    if (!path) {
        return L"";
    }
    while (*path) {
        if (*path == L'\\' || *path == L'/') {
            base = path + 1;
        }
        path++;
    }
    return base;
}

void mo_path_dirname(const WCHAR *path, WCHAR *out, size_t outChars)
{
    size_t len;
    if (!out || outChars == 0) {
        return;
    }
    out[0] = 0;
    if (!path) {
        return;
    }
    len = wcslen(path);
    while (len > 0 && (path[len - 1] == L'\\' || path[len - 1] == L'/')) {
        len--;
    }
    while (len > 0) {
        if (path[len - 1] == L'\\' || path[len - 1] == L'/') {
            break;
        }
        len--;
    }
    /* Keep the trailing backslash only for a root such as "C:\". */
    if (len > 0) {
        if (len == 3 && path[1] == L':') {
            /* "C:\" */
        } else {
            len--;
        }
    }
    if (len >= outChars) {
        len = outChars - 1;
    }
    wcsncpy(out, path, len);
    out[len] = 0;
}

BOOL mo_path_join(WCHAR *out, size_t outChars, const WCHAR *a, const WCHAR *b)
{
    size_t la;
    if (!out || outChars == 0) {
        return FALSE;
    }
    out[0] = 0;
    if (!a) {
        a = L"";
    }
    if (!b) {
        b = L"";
    }
    la = wcslen(a);
    if (la >= outChars) {
        return FALSE;
    }
    wcscpy(out, a);
    while (la > 0 && (out[la - 1] == L'\\' || out[la - 1] == L'/')) {
        out[--la] = 0;
    }
    if (la > 0 && b[0] != L'\\' && b[0] != L'/') {
        if (la + 1 >= outChars) {
            return FALSE;
        }
        out[la++] = L'\\';
        out[la] = 0;
    }
    while (b[0] == L'\\' || b[0] == L'/') {
        b++;
    }
    if (la + wcslen(b) >= outChars) {
        return FALSE;
    }
    wcscpy(out + la, b);
    return TRUE;
}

BOOL mo_file_exists(const WCHAR *path)
{
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL mo_dir_exists(const WCHAR *path)
{
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL mo_ensure_dir_tree(const WCHAR *path)
{
    WCHAR tmp[1024];
    size_t len;
    size_t i;

    if (!path || !path[0]) {
        return FALSE;
    }
    len = wcslen(path);
    if (len >= 1024) {
        return FALSE;
    }
    wcscpy(tmp, path);
    for (i = 0; i < len; i++) {
        if (tmp[i] == L'\\' || tmp[i] == L'/') {
            WCHAR saved = tmp[i];
            if (i == 0 || (i == 2 && tmp[1] == L':')) {
                continue;
            }
            tmp[i] = 0;
            if (!CreateDirectoryW(tmp, NULL)) {
                DWORD err = GetLastError();
                if (err != ERROR_ALREADY_EXISTS) {
                    tmp[i] = saved;
                    return FALSE;
                }
            }
            tmp[i] = saved;
        }
    }
    if (!CreateDirectoryW(tmp, NULL)) {
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS) {
            return FALSE;
        }
    }
    return mo_dir_exists(tmp);
}

BOOL mo_recursive_delete(const WCHAR *path)
{
    WCHAR pattern[1024];
    WCHAR child[1024];
    WIN32_FIND_DATAW fd;
    HANDLE find;
    BOOL ok = TRUE;

    if (!path || wcslen(path) < 4) {
        return FALSE; /* never delete a drive root */
    }
    if (!mo_dir_exists(path)) {
        return TRUE;
    }

    if (!mo_path_join(pattern, 1024, path, L"*")) {
        return FALSE;
    }
    find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) {
        return DeleteFileW(path) ? TRUE : GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        if (!mo_path_join(child, 1024, path, fd.cFileName)) {
            ok = FALSE;
            continue;
        }
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!mo_recursive_delete(child)) {
                ok = FALSE;
            }
        } else {
            SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(child)) {
                DWORD err = GetLastError();
                if (err != ERROR_FILE_NOT_FOUND) {
                    ok = FALSE;
                }
            }
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);

    if (!RemoveDirectoryW(path)) {
        DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
            ok = FALSE;
        }
    }
    return ok;
}

BOOL mo_get_appdata_dir(WCHAR *out, size_t outChars)
{
    DWORD n = GetEnvironmentVariableW(L"APPDATA", out, (DWORD)outChars);
    return n > 0 && n < outChars;
}

BOOL mo_get_localappdata_dir(WCHAR *out, size_t outChars)
{
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", out, (DWORD)outChars);
    return n > 0 && n < outChars;
}

void mo_sanitize_name(const WCHAR *in, WCHAR *out, size_t outChars)
{
    size_t i = 0;
    if (!out || outChars == 0) {
        return;
    }
    if (!in) {
        in = L"";
    }
    for (; in[i] && i + 1 < outChars; i++) {
        WCHAR c = in[i];
        if (c < 32 || wcschr(L"<>:\"/\\|?*", c)) {
            c = L'_';
        }
        out[i] = c;
    }
    out[i] = 0;
    if (out[0] == 0 && outChars >= 2) {
        out[0] = L'_';
        out[1] = 0;
    }
}

void mo_trim(WCHAR *s)
{
    size_t len;
    size_t start = 0;
    if (!s) {
        return;
    }
    len = wcslen(s);
    while (len > 0 && (s[len - 1] == L' ' || s[len - 1] == L'\t' || s[len - 1] == L'\r' ||
                       s[len - 1] == L'\n')) {
        s[--len] = 0;
    }
    while (s[start] == L' ' || s[start] == L'\t') {
        start++;
    }
    if (start > 0) {
        memmove(s, s + start, (len - start + 1) * sizeof(WCHAR));
    }
}

BOOL mo_parse_u32(const WCHAR *s, DWORD *out)
{
    DWORD value = 0;
    if (!s || !*s) {
        return FALSE;
    }
    while (*s) {
        if (*s < L'0' || *s > L'9') {
            return FALSE;
        }
        value = value * 10u + (DWORD)(*s - L'0');
        s++;
    }
    if (out) {
        *out = value;
    }
    return TRUE;
}

BOOL mo_contains_ci(const WCHAR *haystack, const WCHAR *needle)
{
    size_t nlen;
    if (!haystack || !needle) {
        return FALSE;
    }
    nlen = wcslen(needle);
    if (nlen == 0) {
        return TRUE;
    }
    for (; *haystack; haystack++) {
        if (_wcsnicmp(haystack, needle, nlen) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}
