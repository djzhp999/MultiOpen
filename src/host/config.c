/*
 * Configuration persistence (JSON, UTF-8).
 *
 * Parsing uses the vendored jsmn tokenizer; writing is done with a small wide
 * string builder and converted to UTF-8 before being written to disk. The file
 * lives in %APPDATA%\MultiOpen\config.json unless --config overrides it.
 */
#include "app.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

#define JSMN_STATIC
#include "../../third_party/jsmn/jsmn.h"

#define MO_CONFIG_MAX_TOKENS 2048
#define MO_CONFIG_VERSION 2

typedef struct _WBuf {
    WCHAR *buf;
    size_t cap;
    size_t len;
} WBuf;

static void wb_append(WBuf *b, const WCHAR *s)
{
    size_t n = wcslen(s);
    if (b->len + n + 1 > b->cap) {
        size_t newCap = b->cap ? b->cap * 2 : 4096;
        WCHAR *nb;
        while (newCap < b->len + n + 1) {
            newCap *= 2;
        }
        nb = (WCHAR *)HeapReAlloc(GetProcessHeap(), 0, b->buf, newCap * sizeof(WCHAR));
        if (!nb) {
            return;
        }
        b->buf = nb;
        b->cap = newCap;
    }
    memcpy(b->buf + b->len, s, (n + 1) * sizeof(WCHAR));
    b->len += n;
}

static void wb_appendf(WBuf *b, const WCHAR *fmt, ...)
{
    WCHAR tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(tmp, 2047, fmt, ap);
    va_end(ap);
    tmp[2047] = 0;
    wb_append(b, tmp);
}

static void wb_append_escaped(WBuf *b, const WCHAR *s)
{
    WCHAR tmp[4];
    if (!s) {
        s = L"";
    }
    wb_append(b, L"\"");
    for (; *s; s++) {
        switch (*s) {
        case L'"':
            wb_append(b, L"\\\"");
            break;
        case L'\\':
            wb_append(b, L"\\\\");
            break;
        case L'\n':
            wb_append(b, L"\\n");
            break;
        case L'\r':
            wb_append(b, L"\\r");
            break;
        case L'\t':
            wb_append(b, L"\\t");
            break;
        default:
            if (*s < 0x20) {
                mo_swprintf(tmp, 4, L"\\u%04x", (unsigned)*s);
                wb_append(b, tmp);
            } else {
                tmp[0] = *s;
                tmp[1] = 0;
                wb_append(b, tmp);
            }
            break;
        }
    }
    wb_append(b, L"\"");
}

TargetConfig target_default(void)
{
    TargetConfig t;
    memset(&t, 0, sizeof(t));
    t.mode = MODE_RACE;
    t.count = 2;
    wcscpy(t.hooks.strongSuffixes, L".lock;.pid;.mutex");
    return t;
}

static void strip_extension(const WCHAR *base, WCHAR *out, size_t outChars)
{
    const WCHAR *dot = wcsrchr(base, L'.');
    size_t len = dot ? (size_t)(dot - base) : wcslen(base);
    if (len >= outChars) {
        len = outChars - 1;
    }
    wcsncpy(out, base, len);
    out[len] = 0;
}

void target_defaults_from_exe(TargetConfig *t, const WCHAR *exePath)
{
    WCHAR base[128];
    if (!t || !exePath) {
        return;
    }
    *t = target_default();
    wcsncpy(t->exePath, exePath, 1023);
    t->exePath[1023] = 0;
    mo_path_dirname(exePath, t->workDir, 1024);
    mo_sanitize_name(mo_path_basename(exePath), base, 128);
    strip_extension(base, t->name, 128);
    if (t->name[0] == 0) {
        wcscpy(t->name, L"target");
    }
}

BOOL config_upsert(AppConfig *cfg, const TargetConfig *t)
{
    int i;
    if (!cfg || !t || !t->exePath[0]) {
        return FALSE;
    }
    for (i = 0; i < cfg->targetCount; i++) {
        if (_wcsicmp(cfg->targets[i].exePath, t->exePath) == 0) {
            cfg->targets[i] = *t;
            return TRUE;
        }
    }
    if (cfg->targetCount >= MO_MAX_TARGETS) {
        return FALSE;
    }
    cfg->targets[cfg->targetCount++] = *t;
    return TRUE;
}

void app_config_path(WCHAR *out, size_t outChars)
{
    WCHAR appdata[1024];
    WCHAR dir[1024];
    out[0] = 0;
    if (!mo_get_appdata_dir(appdata, 1024)) {
        return;
    }
    mo_path_join(dir, 1024, appdata, L"MultiOpen");
    mo_path_join(out, outChars, dir, L"config.json");
}

/* ---- JSON parsing ---- */

static BOOL tok_eq(const char *js, const jsmntok_t *t, const char *s)
{
    size_t len = strlen(s);
    return t->type == JSMN_STRING && (size_t)(t->end - t->start) == len &&
           strncmp(js + t->start, s, len) == 0;
}

static BOOL tok_bool(const char *js, const jsmntok_t *t)
{
    int len = t->end - t->start;
    return len == 4 && strncmp(js + t->start, "true", 4) == 0;
}

static int parse_u32_tok(const char *js, const jsmntok_t *t, int defVal)
{
    int value = 0;
    for (int i = t->start; i < t->end; i++) {
        char c = js[i];
        if (c < '0' || c > '9') {
            break;
        }
        value = value * 10 + (c - '0');
        if (value > 1000000) {
            return defVal;
        }
    }
    return value;
}

static void utf8_emit(unsigned cp, char *out, size_t *pos, size_t cap)
{
    if (cp < 0x80) {
        if (*pos + 1 < cap) {
            out[(*pos)++] = (char)cp;
        }
    } else if (cp < 0x800) {
        if (*pos + 2 < cap) {
            out[(*pos)++] = (char)(0xC0 | (cp >> 6));
            out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (cp < 0x10000) {
        if (*pos + 3 < cap) {
            out[(*pos)++] = (char)(0xE0 | (cp >> 12));
            out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (*pos + 4 < cap) {
            out[(*pos)++] = (char)(0xF0 | (cp >> 18));
            out[(*pos)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
        }
    }
}

static int hex4(const char *s)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= c - '0';
        } else if (c >= 'a' && c <= 'f') {
            v |= c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            v |= c - 'A' + 10;
        } else {
            return -1;
        }
    }
    return v;
}

static void tok_to_wstr(const char *js, const jsmntok_t *t, WCHAR *out, size_t outChars)
{
    char utf8[2048];
    size_t pos = 0;
    const char *s = js + t->start;
    const char *end = js + t->end;

    if (!out || outChars == 0) {
        return;
    }
    out[0] = 0;
    if (t->type != JSMN_STRING) {
        return;
    }
    while (s < end && pos + 8 < sizeof(utf8)) {
        if (*s == '\\' && s + 1 < end) {
            s++;
            switch (*s) {
            case '"': utf8_emit('"', utf8, &pos, sizeof(utf8)); s++; break;
            case '\\': utf8_emit('\\', utf8, &pos, sizeof(utf8)); s++; break;
            case '/': utf8_emit('/', utf8, &pos, sizeof(utf8)); s++; break;
            case 'b': utf8_emit('\b', utf8, &pos, sizeof(utf8)); s++; break;
            case 'f': utf8_emit('\f', utf8, &pos, sizeof(utf8)); s++; break;
            case 'n': utf8_emit('\n', utf8, &pos, sizeof(utf8)); s++; break;
            case 'r': utf8_emit('\r', utf8, &pos, sizeof(utf8)); s++; break;
            case 't': utf8_emit('\t', utf8, &pos, sizeof(utf8)); s++; break;
            case 'u': {
                int cp = 0;
                if (s + 5 <= end) {
                    cp = hex4(s + 1);
                }
                if (cp < 0) {
                    cp = '?';
                    s++;
                } else {
                    s += 5;
                    if (cp >= 0xD800 && cp <= 0xDBFF && s + 5 < end && s[0] == '\\' && s[1] == 'u') {
                        int lo = hex4(s + 2);
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            s += 6;
                        }
                    }
                    utf8_emit((unsigned)cp, utf8, &pos, sizeof(utf8));
                }
                break;
            }
            default:
                utf8_emit((unsigned char)*s, utf8, &pos, sizeof(utf8));
                s++;
                break;
            }
        } else {
            utf8_emit((unsigned char)*s, utf8, &pos, sizeof(utf8));
            s++;
        }
    }
    utf8[pos] = 0;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, (int)outChars);
    out[outChars - 1] = 0;
}

static int skip_tokens(const jsmntok_t *t, int i)
{
    int end = i + 1;
    int children = 0;
    if (t[i].type == JSMN_OBJECT) {
        children = t[i].size * 2;
    } else if (t[i].type == JSMN_ARRAY) {
        children = t[i].size;
    }
    for (int c = 0; c < children; c++) {
        end = skip_tokens(t, end);
    }
    return end;
}

static LaunchMode parse_mode(const WCHAR *s)
{
    if (_wcsicmp(s, L"isolated") == 0) {
        return MODE_ISOLATED;
    }
    if (_wcsicmp(s, L"both") == 0) {
        return MODE_BOTH;
    }
    if (_wcsicmp(s, L"inject") == 0) {
        return MODE_INJECT;
    }
    return MODE_RACE;
}

static const WCHAR *mode_to_string(LaunchMode mode)
{
    switch (mode) {
    case MODE_ISOLATED: return L"isolated";
    case MODE_BOTH: return L"both";
    case MODE_INJECT: return L"inject";
    case MODE_RACE:
    default: return L"race";
    }
}

static int parse_hooks(const char *js, const jsmntok_t *toks, int i, HookSettings *h)
{
    const jsmntok_t *obj = &toks[i];
    int idx = i + 1;
    for (int p = 0; p < obj->size; p++) {
        const jsmntok_t *key = &toks[idx++];
        const jsmntok_t *val = &toks[idx];
        if (tok_eq(js, key, "strongSuffixes")) {
            if (val->type == JSMN_STRING) {
                tok_to_wstr(js, val, h->strongSuffixes, 256);
            } else if (val->type == JSMN_ARRAY) {
                int elem = idx + 1;
                h->strongSuffixes[0] = 0;
                for (int e = 0; e < val->size; e++) {
                    WCHAR w[64];
                    if (toks[elem].type == JSMN_STRING) {
                        tok_to_wstr(js, &toks[elem], w, 64);
                        if (h->strongSuffixes[0] && wcslen(h->strongSuffixes) + 1 < 256) {
                            wcscat(h->strongSuffixes, L";");
                        }
                        if (wcslen(h->strongSuffixes) + wcslen(w) < 256) {
                            wcscat(h->strongSuffixes, w);
                        }
                    }
                    elem = skip_tokens(toks, elem);
                }
            }
        } else if (tok_eq(js, key, "namedObjects")) {
            h->namedObjects = tok_bool(js, val);
        } else if (tok_eq(js, key, "fileLock") || tok_eq(js, key, "fileStrongMode")) {
            if (tok_bool(js, val)) {
                h->fileStrongMode = TRUE;
            }
        } else if (tok_eq(js, key, "registry")) {
            h->registry = tok_bool(js, val);
        } else if (tok_eq(js, key, "denyTerminate")) {
            h->denyTerminate = tok_bool(js, val);
        } else if (tok_eq(js, key, "hideFromEnum")) {
            h->hideFromEnum = tok_bool(js, val);
        } else if (tok_eq(js, key, "windowHook")) {
            h->windowHook = tok_bool(js, val);
        }
        idx = skip_tokens(toks, idx);
    }
    return idx;
}

static int parse_target(const char *js, const jsmntok_t *toks, int i, TargetConfig *t)
{
    const jsmntok_t *obj = &toks[i];
    int idx = i + 1;
    for (int p = 0; p < obj->size; p++) {
        const jsmntok_t *key = &toks[idx++];
        const jsmntok_t *val = &toks[idx];
        if (tok_eq(js, key, "name")) {
            tok_to_wstr(js, val, t->name, 128);
        } else if (tok_eq(js, key, "exePath")) {
            tok_to_wstr(js, val, t->exePath, 1024);
        } else if (tok_eq(js, key, "workDir")) {
            tok_to_wstr(js, val, t->workDir, 1024);
        } else if (tok_eq(js, key, "args")) {
            tok_to_wstr(js, val, t->args, 2048);
        } else if (tok_eq(js, key, "mode")) {
            WCHAR w[32];
            tok_to_wstr(js, val, w, 32);
            t->mode = parse_mode(w);
        } else if (tok_eq(js, key, "count")) {
            t->count = parse_u32_tok(js, val, 2);
        } else if (tok_eq(js, key, "diag")) {
            t->diag = tok_bool(js, val);
        } else if (tok_eq(js, key, "hooks") && val->type == JSMN_OBJECT) {
            idx = parse_hooks(js, toks, idx, &t->hooks);
            continue;
        }
        idx = skip_tokens(toks, idx);
    }
    if (t->workDir[0] == 0) {
        mo_path_dirname(t->exePath, t->workDir, 1024);
    }
    if (t->name[0] == 0) {
        mo_sanitize_name(mo_path_basename(t->exePath), t->name, 128);
    }
    if (t->count <= 0 || t->count > MO_MAX_INSTANCES) {
        t->count = 2;
    }
    return idx;
}

BOOL config_load(AppConfig *cfg, const WCHAR *path, MoLogFn log, void *ctx)
{
    HANDLE file;
    BYTE *data = NULL;
    DWORD size = 0;
    DWORD got = 0;
    char *js;
    size_t jsLen;
    jsmn_parser parser;
    jsmntok_t toks[MO_CONFIG_MAX_TOKENS];
    int r;
    int i;
    BOOL success = FALSE;

    memset(cfg, 0, sizeof(*cfg));
    cfg->version = 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return TRUE; /* no config yet: empty model */
    }
    size = GetFileSize(file, NULL);
    if (size == 0 || size > 1024 * 1024) {
        CloseHandle(file);
        return TRUE;
    }
    data = (BYTE *)HeapAlloc(GetProcessHeap(), 0, size + 1);
    if (!data) {
        CloseHandle(file);
        return FALSE;
    }
    if (!ReadFile(file, data, size, &got, NULL)) {
        got = 0;
    }
    CloseHandle(file);
    data[got] = 0;

    js = (char *)data;
    jsLen = got;
    if (jsLen >= 3 && (unsigned char)js[0] == 0xEF && (unsigned char)js[1] == 0xBB &&
        (unsigned char)js[2] == 0xBF) {
        js += 3;
        jsLen -= 3;
    }

    jsmn_init(&parser);
    r = jsmn_parse(&parser, js, jsLen, toks, MO_CONFIG_MAX_TOKENS);
    if (r < 0 || r == 0 || toks[0].type != JSMN_OBJECT) {
        mo_log(log, ctx, L"[配置] config.json 解析失败 (jsmn=%d)，使用空配置", r);
        HeapFree(GetProcessHeap(), 0, data);
        return FALSE;
    }

    i = 1;
    for (int p = 0; p < toks[0].size; p++) {
        const jsmntok_t *key = &toks[i++];
        const jsmntok_t *val = &toks[i];
        if (tok_eq(js, key, "version")) {
            cfg->version = parse_u32_tok(js, val, 0);
            i = skip_tokens(toks, i);
            continue;
        }
        if (tok_eq(js, key, "targets") && val->type == JSMN_ARRAY) {
            int arrIndex = i + 1;
            for (int e = 0; e < val->size; e++) {
                if (toks[arrIndex].type == JSMN_OBJECT && cfg->targetCount < MO_MAX_TARGETS) {
                    TargetConfig t = target_default();
                    arrIndex = parse_target(js, toks, arrIndex, &t);
                    cfg->targets[cfg->targetCount++] = t;
                } else {
                    arrIndex = skip_tokens(toks, arrIndex);
                }
            }
            i = arrIndex;
            success = TRUE;
            continue;
        }
        i = skip_tokens(toks, i);
    }
    HeapFree(GetProcessHeap(), 0, data);
    (void)success;

    /*
     * Migration from pre-versioned configs: older configs were saved by the
     * old GUI where Isolated/Both/Race were easy to pick and persisted; the
     * simplified GUI promises Inject + namedObjects for programs like Weixin.
     * Reset such legacy targets to Inject once; after this the config carries
     * "version": 2 and later explicit choices are preserved.
     */
    if (cfg->version < MO_CONFIG_VERSION) {
        for (int t = 0; t < cfg->targetCount; t++) {
            TargetConfig *tc = &cfg->targets[t];
            /*
             * Legacy targets often carry experimental settings from the old
             * GUI (Isolated/Both, all hooks incl. denyTerminate/windowHook...).
             * Reset to the safe simplified-GUI default once: Inject +
             * namedObjects only. After saving as version 2, later explicit
             * choices are preserved.
             */
            tc->mode = MODE_INJECT;
            tc->hooks.namedObjects = TRUE;
            tc->hooks.fileStrongMode = FALSE;
            tc->hooks.registry = FALSE;
            tc->hooks.denyTerminate = FALSE;
            tc->hooks.hideFromEnum = FALSE;
            tc->hooks.windowHook = FALSE;
            tc->diag = FALSE;
            if (!tc->hooks.strongSuffixes[0]) {
                wcscpy(tc->hooks.strongSuffixes, L".lock;.pid;.mutex");
            }
        }
    }
    return TRUE;
}

BOOL config_save(const AppConfig *cfg, const WCHAR *path, MoLogFn log, void *ctx)
{
    WBuf b;
    WCHAR dir[1024];
    int utf8Len;
    char *utf8;
    HANDLE file;
    DWORD written;
    BOOL ok;

    memset(&b, 0, sizeof(b));
    wb_appendf(&b, L"{\n  \"version\": %d,\n  \"targets\": [\n", MO_CONFIG_VERSION);
    for (int i = 0; i < cfg->targetCount; i++) {
        const TargetConfig *t = &cfg->targets[i];
        wb_append(&b, L"    {\n      \"name\": ");
        wb_append_escaped(&b, t->name);
        wb_append(&b, L",\n      \"exePath\": ");
        wb_append_escaped(&b, t->exePath);
        wb_append(&b, L",\n      \"workDir\": ");
        wb_append_escaped(&b, t->workDir);
        wb_append(&b, L",\n      \"args\": ");
        wb_append_escaped(&b, t->args);
        wb_appendf(&b, L",\n      \"mode\": \"%s\",\n      \"count\": %d,\n      \"diag\": %s,\n",
                   mode_to_string(t->mode), t->count, t->diag ? L"true" : L"false");
        wb_append(&b, L"      \"hooks\": {\n");
        wb_appendf(&b, L"        \"namedObjects\": %s,\n", t->hooks.namedObjects ? L"true" : L"false");
        wb_appendf(&b, L"        \"fileLock\": %s,\n", t->hooks.fileStrongMode ? L"true" : L"false");
        wb_appendf(&b, L"        \"fileStrongMode\": %s,\n", t->hooks.fileStrongMode ? L"true" : L"false");
        wb_append(&b, L"        \"strongSuffixes\": ");
        wb_append_escaped(&b, t->hooks.strongSuffixes);
        wb_appendf(&b, L",\n        \"registry\": %s,\n", t->hooks.registry ? L"true" : L"false");
        wb_appendf(&b, L"        \"denyTerminate\": %s,\n", t->hooks.denyTerminate ? L"true" : L"false");
        wb_appendf(&b, L"        \"hideFromEnum\": %s,\n", t->hooks.hideFromEnum ? L"true" : L"false");
        wb_appendf(&b, L"        \"windowHook\": %s\n", t->hooks.windowHook ? L"true" : L"false");
        wb_append(&b, L"      }\n    }");
        wb_append(&b, (i + 1 < cfg->targetCount) ? L",\n" : L"\n");
    }
    wb_append(&b, L"  ]\n}\n");

    if (!b.buf) {
        return FALSE;
    }

    mo_path_dirname(path, dir, 1024);
    if (dir[0] && !mo_ensure_dir_tree(dir)) {
        mo_log(log, ctx, L"[配置] 无法创建目录 %ls", dir);
        HeapFree(GetProcessHeap(), 0, b.buf);
        return FALSE;
    }

    utf8Len = WideCharToMultiByte(CP_UTF8, 0, b.buf, -1, NULL, 0, NULL, NULL);
    utf8 = (char *)HeapAlloc(GetProcessHeap(), 0, utf8Len > 0 ? (size_t)utf8Len : 1);
    if (!utf8) {
        HeapFree(GetProcessHeap(), 0, b.buf);
        return FALSE;
    }
    WideCharToMultiByte(CP_UTF8, 0, b.buf, -1, utf8, utf8Len, NULL, NULL);

    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok = file != INVALID_HANDLE_VALUE;
    if (ok) {
        ok = WriteFile(file, utf8, (DWORD)(utf8Len - 1), &written, NULL) &&
             written == (DWORD)(utf8Len - 1);
        CloseHandle(file);
    }
    if (!ok) {
        mo_log(log, ctx, L"[配置] 保存失败: %ls (错误 %lu)", path, GetLastError());
    }
    HeapFree(GetProcessHeap(), 0, utf8);
    HeapFree(GetProcessHeap(), 0, b.buf);
    return ok;
}
