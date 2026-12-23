/*
 * No-CRT replacements for the handful of memory/string routines the payload
 * and MinHook need, plus environment parsing.
 */
#include "payload.h"

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    while (n--) {
        *d++ = (unsigned char)c;
    }
    return dst;
}

size_t mo_wcslen(const WCHAR *s)
{
    size_t n = 0;
    if (!s) {
        return 0;
    }
    while (s[n]) {
        n++;
    }
    return n;
}

static WCHAR mo_up(WCHAR c)
{
    if (c >= L'a' && c <= L'z') {
        return (WCHAR)(c - L'a' + L'A');
    }
    return c;
}

const WCHAR *mo_wcschr(const WCHAR *s, WCHAR c)
{
    if (!s) {
        return NULL;
    }
    while (*s) {
        if (*s == c) {
            return s;
        }
        s++;
    }
    return NULL;
}

int mo_wcsicmp(const WCHAR *a, const WCHAR *b)
{
    if (!a) {
        a = L"";
    }
    if (!b) {
        b = L"";
    }
    for (;;) {
        WCHAR ca = mo_up(*a);
        WCHAR cb = mo_up(*b);
        if (ca != cb) {
            return (int)ca - (int)cb;
        }
        if (ca == 0) {
            return 0;
        }
        a++;
        b++;
    }
}

int mo_wcsnicmp(const WCHAR *a, const WCHAR *b, size_t n)
{
    while (n--) {
        WCHAR ca = mo_up(*a);
        WCHAR cb = mo_up(*b);
        if (ca != cb) {
            return (int)ca - (int)cb;
        }
        if (ca == 0) {
            return 0;
        }
        a++;
        b++;
    }
    return 0;
}

void mo_strcpy(WCHAR *dst, const WCHAR *src, size_t maxChars)
{
    size_t i = 0;
    if (!dst || maxChars == 0) {
        return;
    }
    if (src) {
        for (; i + 1 < maxChars && src[i]; i++) {
            dst[i] = src[i];
        }
    }
    dst[i] = 0;
}

void mo_strcat(WCHAR *dst, const WCHAR *src, size_t maxChars)
{
    size_t len = mo_wcslen(dst);
    if (!src || len + 1 >= maxChars) {
        return;
    }
    mo_strcpy(dst + len, src, maxChars - len);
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

static DWORD mo_read_dword_env(const WCHAR *name, DWORD fallback)
{
    WCHAR buf[32];
    DWORD n = GetEnvironmentVariableW(name, buf, 32);
    DWORD value = 0;
    BOOL any = FALSE;
    if (n == 0 || n >= 32) {
        return fallback;
    }
    for (DWORD i = 0; i < n; i++) {
        WCHAR c = buf[i];
        DWORD digit;
        if (c >= L'0' && c <= L'9') {
            digit = (DWORD)(c - L'0');
        } else if (c >= L'a' && c <= L'f') {
            digit = (DWORD)(c - L'a' + 10);
        } else if (c >= L'A' && c <= L'F') {
            digit = (DWORD)(c - L'A' + 10);
        } else {
            continue;
        }
        value = value * 16u + digit;
        any = TRUE;
    }
    return any ? value : fallback;
}

static void mo_load_strong_suffixes(void)
{
    WCHAR buf[512];
    DWORD n = GetEnvironmentVariableW(MO_ENV_STRONG_SUFFIXES, buf, 512);
    DWORD start = 0;
    if (n == 0 || n >= 512) {
        return;
    }
    for (DWORD i = 0; i <= n; i++) {
        if (i == n || buf[i] == L';' || buf[i] == L',') {
            DWORD len = i - start;
            while (len > 0 && (buf[start] == L' ' || buf[start] == L'\t')) {
                start++;
                len--;
            }
            while (len > 0 && (buf[start + len - 1] == L' ' || buf[start + len - 1] == L'\t')) {
                len--;
            }
            if (len > 0 && len <= MO_MAX_SUFFIX_CHARS && g_mo.strongSuffixCount < MO_MAX_STRONG_SUFFIXES) {
                WCHAR *dst = g_mo.strongSuffixes[g_mo.strongSuffixCount];
                for (DWORD j = 0; j < len; j++) {
                    dst[j] = buf[start + j];
                }
                dst[len] = 0;
                g_mo.strongSuffixCount++;
            }
            start = i + 1;
        }
    }
}

void mo_load_config(void)
{
    WCHAR buf[64];
    DWORD n;
    WCHAR modulePath[600];

    memset(&g_mo, 0, sizeof(g_mo));

    n = GetEnvironmentVariableW(MO_ENV_GROUP, buf, 32);
    if (n > 0 && n < 32) {
        mo_strcpy(g_mo.group, buf, 32);
    }

    g_mo.hooks = mo_read_dword_env(MO_ENV_HOOKS, 0);

    n = GetEnvironmentVariableW(MO_ENV_HIDE_NAME, buf, 64);
    if (n > 0 && n < 64) {
        mo_strcpy(g_mo.hideName, buf, 260);
    } else if (GetModuleFileNameW(NULL, modulePath, 600) > 0) {
        mo_strcpy(g_mo.hideName, mo_basename(modulePath), 260);
    }

    mo_load_strong_suffixes();

    n = GetEnvironmentVariableW(MO_ENV_DIAG, buf, 16);
    if (n > 0 && n < 16) {
        g_mo.diagEnvSeen = TRUE;
        if (buf[0] == L'1') {
            g_mo.diagEnabled = TRUE;
        }
    }

    n = GetEnvironmentVariableW(MO_ENV_DIAG_MAP, g_mo.diagMapName, 64);
    if (n == 0 || n >= 64) {
        g_mo.diagMapName[0] = 0;
    }
}

void mo_build_suffix(void)
{
    g_mo.suffix[0] = 0;
    if (g_mo.group[0] == 0) {
        return;
    }
    mo_strcpy(g_mo.suffix, L"_G", 40);
    mo_strcat(g_mo.suffix, g_mo.group, 40);
}
