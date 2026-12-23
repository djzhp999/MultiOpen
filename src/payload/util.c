/*
 * No-CRT replacements for the handful of memory/string routines the payload
 * and MinHook need, plus environment parsing.
 */
#include "payload.h"

/* Declared here explicitly so the payload does not depend on header feature
 * macros; kernel32 has exported CompareStringOrdinal since Windows 7. */
WINBASEAPI int WINAPI CompareStringOrdinal(LPCWCH lpString1, int cchCount1,
                                           LPCWCH lpString2, int cchCount2, BOOL bIgnoreCase);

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

/* ---- child tracking ---- */

void mo_note_child_pid(DWORD pid)
{
    LONG n = InterlockedIncrement(&g_mo.childPidCount) - 1;
    g_mo.childPids[n % 32] = pid;
}

BOOL mo_is_child_pid(DWORD pid)
{
    LONG n = InterlockedCompareExchange(&g_mo.childPidCount, 0, 0);
    LONG limit = n > 32 ? 32 : n;
    for (LONG i = 0; i < limit; i++) {
        if (g_mo.childPids[i] == pid) {
            return TRUE;
        }
    }
    return FALSE;
}

/* ---- environment block helpers for propagated children ---- */

static size_t mo_env_name_len(const WCHAR *entry)
{
    const WCHAR *eq;
    if (!entry) {
        return 0;
    }
    eq = (entry[0] == L'=') ? mo_wcschr(entry + 1, L'=') : mo_wcschr(entry, L'=');
    return eq ? (size_t)(eq - entry) : mo_wcslen(entry);
}

static BOOL mo_env_name_eq(const WCHAR *a, const WCHAR *b)
{
    size_t la = mo_env_name_len(a);
    size_t lb = mo_env_name_len(b);
    return la == lb && mo_wcsnicmp(a, b, la) == 0;
}

static int mo_env_entry_cmp(const WCHAR *a, const WCHAR *b)
{
    size_t la = mo_env_name_len(a);
    size_t lb = mo_env_name_len(b);
    size_t common = la < lb ? la : lb;
    int r = CompareStringOrdinal(a, (int)common, b, (int)common, TRUE);
    if (r != CSTR_EQUAL) {
        return r - CSTR_EQUAL;
    }
    if (la != lb) {
        return la < lb ? -1 : 1;
    }
    r = CompareStringOrdinal(a, -1, b, -1, TRUE);
    return r - CSTR_EQUAL;
}

/*
 * When the target supplies its own environment block to CreateProcess, the
 * child would lose ProcessGroup and friends. Copy the block, replace our
 * variables with this process' current values, and return a newly allocated
 * sorted block. Returns NULL when the input is NULL (inherit parent env).
 */
LPVOID mo_env_with_overrides(LPVOID envBlock)
{
    static const WCHAR *names[] = {
        MO_ENV_GROUP, MO_ENV_HOOKS, MO_ENV_STRONG_SUFFIXES,
        MO_ENV_HIDE_NAME, MO_ENV_DIAG, MO_ENV_DIAG_MAP
    };
    const WCHAR *p;
    const WCHAR **items;
    WCHAR *owned[6];
    int overrides = 0;
    int itemCount = 0;
    const int cap = 4096;
    size_t total;
    WCHAR *block;
    WCHAR *dst;
    WCHAR value[1024];

    if (!envBlock) {
        return NULL;
    }
    for (int i = 0; i < 6; i++) {
        owned[i] = NULL;
    }
    items = (const WCHAR **)HeapAlloc(GetProcessHeap(), 0, (size_t)cap * sizeof(WCHAR *));
    if (!items) {
        return NULL;
    }

    for (int i = 0; i < 6; i++) {
        DWORD got = GetEnvironmentVariableW(names[i], value, 1024);
        if (got > 0 && got < 1024) {
            size_t nlen = mo_wcslen(names[i]);
            WCHAR *entry = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, (nlen + got + 2) * sizeof(WCHAR));
            if (entry) {
                memcpy(entry, names[i], nlen * sizeof(WCHAR));
                entry[nlen] = L'=';
                memcpy(entry + nlen + 1, value, (got + 1) * sizeof(WCHAR));
                owned[overrides++] = entry;
            }
        }
    }

    for (p = (const WCHAR *)envBlock; *p; p += mo_wcslen(p) + 1) {
        BOOL overridden = FALSE;
        for (int i = 0; i < overrides; i++) {
            if (mo_env_name_eq(p, owned[i])) {
                overridden = TRUE;
                break;
            }
        }
        if (!overridden && itemCount < cap) {
            items[itemCount++] = p;
        }
    }
    for (int i = 0; i < overrides && itemCount < cap; i++) {
        items[itemCount++] = owned[i];
    }

    /* Insertion sort by variable name in Windows' ordinal order. */
    for (int i = 1; i < itemCount; i++) {
        const WCHAR *key = items[i];
        int j = i - 1;
        while (j >= 0 && mo_env_entry_cmp(items[j], key) > 0) {
            items[j + 1] = items[j];
            j--;
        }
        items[j + 1] = key;
    }

    total = 2;
    for (int i = 0; i < itemCount; i++) {
        total += mo_wcslen(items[i]) + 1;
    }
    block = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, total * sizeof(WCHAR));
    if (block) {
        dst = block;
        for (int i = 0; i < itemCount; i++) {
            size_t len = mo_wcslen(items[i]);
            memcpy(dst, items[i], (len + 1) * sizeof(WCHAR));
            dst += len + 1;
        }
        *dst = 0;
    }

    for (int i = 0; i < overrides; i++) {
        if (owned[i]) {
            HeapFree(GetProcessHeap(), 0, owned[i]);
        }
    }
    HeapFree(GetProcessHeap(), 0, items);
    return block;
}
