/*
 * Payload helpers shared by the hook modules: name rewriting, suffix tests
 * and path utilities.
 */
#include "payload.h"

MO_STATE g_mo;

BOOL mo_starts_with_ci(const WCHAR *s, const WCHAR *prefix)
{
    if (!s || !prefix) {
        return FALSE;
    }
    return mo_wcsnicmp(s, prefix, mo_wcslen(prefix)) == 0;
}

const WCHAR *mo_basename(const WCHAR *path)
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

BOOL mo_ends_with_suffix(const WCHAR *name)
{
    size_t nameLen;
    size_t suffixLen;

    if (!name || !g_mo.suffix[0]) {
        return FALSE;
    }
    nameLen = mo_wcslen(name);
    suffixLen = mo_wcslen(g_mo.suffix);
    if (nameLen < suffixLen) {
        return FALSE;
    }
    return mo_wcsicmp(name + nameLen - suffixLen, g_mo.suffix) == 0;
}

BOOL mo_name_has_strong_suffix(const WCHAR *name)
{
    if (!name || !g_mo.suffix[0]) {
        return FALSE;
    }
    for (int i = 0; i < g_mo.strongSuffixCount; i++) {
        const WCHAR *suf = g_mo.strongSuffixes[i];
        size_t nameLen = mo_wcslen(name);
        size_t sufLen = mo_wcslen(suf);
        if (sufLen == 0 || nameLen < sufLen) {
            continue;
        }
        if (mo_wcsicmp(name + nameLen - sufLen, suf) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

/*
 * Copy ObjectAttributes and append our group suffix to ObjectName. Returns
 * FALSE when there is no name, the name is already suffixed, or the buffer is
 * too small (in which case the caller passes the original attributes through).
 */
BOOL mo_rewrite_object_attrs(const MO_OBJECT_ATTRIBUTES *in, MO_OBJECT_ATTRIBUTES *out,
                             MO_UNICODE_STRING *us, WCHAR *buf, DWORD bufChars)
{
    const MO_UNICODE_STRING *src;
    size_t len;
    size_t suffixLen;
    size_t i;

    if (!in || !in->ObjectName) {
        return FALSE;
    }
    src = in->ObjectName;
    if (!src->Buffer || src->Length == 0 || !g_mo.suffix[0]) {
        return FALSE;
    }

    len = src->Length / sizeof(WCHAR);
    suffixLen = mo_wcslen(g_mo.suffix);
    if (len + suffixLen + 1 > bufChars || len + suffixLen >= 0x7FFF) {
        return FALSE;
    }
    /* The name is already ours (e.g. a nested create/open); do not double it. */
    if (len >= suffixLen && mo_wcsicmp(src->Buffer + len - suffixLen, g_mo.suffix) == 0) {
        return FALSE;
    }

    for (i = 0; i < len; i++) {
        buf[i] = src->Buffer[i];
    }
    for (i = 0; i < suffixLen; i++) {
        buf[len + i] = g_mo.suffix[i];
    }
    buf[len + suffixLen] = 0;

    us->Length = (USHORT)((len + suffixLen) * sizeof(WCHAR));
    us->MaximumLength = (USHORT)((len + suffixLen + 1) * sizeof(WCHAR));
    us->Buffer = buf;

    *out = *in;
    out->ObjectName = us;
    return TRUE;
}
