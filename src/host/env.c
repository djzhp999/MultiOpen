/*
 * Build a sorted UTF-16 environment block for CreateProcessW from the current
 * process environment plus a set of overrides.
 *
 * The returned block is allocated with HeapAlloc and must be freed with
 * HeapFree(GetProcessHeap(), 0, block).
 */
#include "app.h"
#include <stdlib.h>

static size_t env_entry_name_length(const WCHAR *entry)
{
    const WCHAR *eq;
    if (!entry) {
        return 0;
    }
    /* A leading '=' belongs to the name ("=C:=C:\..."), so the separator is
     * the next '='. */
    eq = (entry[0] == L'=') ? wcschr(entry + 1, L'=') : wcschr(entry, L'=');
    return eq ? (size_t)(eq - entry) : wcslen(entry);
}

static int env_entry_cmp(const void *a, const void *b)
{
    const WCHAR *sa = *(const WCHAR *const *)a;
    const WCHAR *sb = *(const WCHAR *const *)b;
    size_t la = env_entry_name_length(sa);
    size_t lb = env_entry_name_length(sb);
    size_t common = la < lb ? la : lb;
    int r;

    /*
     * Windows sorts the environment block by variable NAME, case-insensitively,
     * in ordinal (uppercase) order. Comparing whole "NAME=value" strings is
     * wrong: for example '(' < '=' would put "ProgramFiles(x86)" before
     * "ProgramFiles". Comparing the names first and only using the length (and
     * then the value) as tie-breakers matches the expected order.
     */
    r = CompareStringOrdinal(sa, (int)common, sb, (int)common, TRUE);
    if (r != CSTR_EQUAL) {
        return r - CSTR_EQUAL;
    }
    if (la != lb) {
        return la < lb ? -1 : 1;
    }
    r = CompareStringOrdinal(sa, -1, sb, -1, TRUE);
    return r - CSTR_EQUAL;
}

static BOOL env_name_matches(const WCHAR *entry, const WCHAR *name)
{
    const WCHAR *eq;
    size_t nameLen = wcslen(name);
    if (!entry || !name) {
        return FALSE;
    }
    if (entry[0] == L'=') {
        eq = wcschr(entry + 1, L'=');
    } else {
        eq = wcschr(entry, L'=');
    }
    if (!eq) {
        return FALSE;
    }
    return (size_t)(eq - entry) == nameLen && _wcsnicmp(entry, name, nameLen) == 0;
}

WCHAR *env_build(const EnvOverride *overrides, int count)
{
    LPWCH base;
    const WCHAR *p;
    WCHAR **items = NULL;
    WCHAR **owned = NULL;
    int itemCount = 0;
    int ownedCount = 0;
    int cap = 2048;
    size_t totalChars = 1;
    WCHAR *block = NULL;

    base = GetEnvironmentStringsW();
    if (!base) {
        return NULL;
    }
    items = (WCHAR **)HeapAlloc(GetProcessHeap(), 0, (size_t)cap * sizeof(WCHAR *));
    owned = (WCHAR **)HeapAlloc(GetProcessHeap(), 0, (size_t)(count > 0 ? count : 1) * sizeof(WCHAR *));
    if (!items || !owned) {
        HeapFree(GetProcessHeap(), 0, items);
        HeapFree(GetProcessHeap(), 0, owned);
        FreeEnvironmentStringsW(base);
        return NULL;
    }

    for (p = base; *p; p += wcslen(p) + 1) {
        BOOL overridden = FALSE;
        for (int i = 0; i < count; i++) {
            if (env_name_matches(p, overrides[i].name)) {
                overridden = TRUE;
                break;
            }
        }
        if (!overridden && itemCount < cap) {
            items[itemCount++] = (WCHAR *)p;
        }
    }

    for (int i = 0; i < count && itemCount < cap && ownedCount < count; i++) {
        size_t nlen = wcslen(overrides[i].name);
        size_t vlen = wcslen(overrides[i].value);
        WCHAR *entry = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, (nlen + vlen + 2) * sizeof(WCHAR));
        if (!entry) {
            continue;
        }
        memcpy(entry, overrides[i].name, nlen * sizeof(WCHAR));
        entry[nlen] = L'=';
        memcpy(entry + nlen + 1, overrides[i].value, (vlen + 1) * sizeof(WCHAR));
        owned[ownedCount++] = entry;
        items[itemCount++] = entry;
    }

    qsort(items, (size_t)itemCount, sizeof(WCHAR *), env_entry_cmp);
    for (int i = 0; i < itemCount; i++) {
        totalChars += wcslen(items[i]) + 1;
    }
    totalChars += 1; /* final extra NUL */

    block = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, totalChars * sizeof(WCHAR));
    if (block) {
        WCHAR *dst = block;
        for (int i = 0; i < itemCount; i++) {
            size_t len = wcslen(items[i]);
            memcpy(dst, items[i], (len + 1) * sizeof(WCHAR));
            dst += len + 1;
        }
        *dst = 0;
    }

    for (int i = 0; i < ownedCount; i++) {
        HeapFree(GetProcessHeap(), 0, owned[i]);
    }
    HeapFree(GetProcessHeap(), 0, owned);
    HeapFree(GetProcessHeap(), 0, items);
    FreeEnvironmentStringsW(base);
    return block;
}
