/*
 * Embedded payload extraction.
 *
 * The host embeds payload64.dll, payload32.dll and Inject32.exe as RCDATA
 * resources so the distribution is a single executable. They are materialized
 * under %LOCALAPPDATA%\MultiOpen\runtime\<version>\ when needed. If the file
 * on disk already matches the embedded data (FNV-1a hash), nothing is written.
 */
#include "app.h"
#include "../common/resource.h"
#include <stdio.h>

static DWORD fnv1a(const BYTE *data, DWORD size)
{
    DWORD h = 2166136261u;
    for (DWORD i = 0; i < size; i++) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

BOOL payload_runtime_dir(WCHAR *out, size_t outChars)
{
    WCHAR base[1024];
    if (!mo_get_localappdata_dir(base, 1024)) {
        if (!mo_get_appdata_dir(base, 1024)) {
            return FALSE;
        }
    }
    if (!mo_path_join(out, outChars, base, L"MultiOpen")) {
        return FALSE;
    }
    if (wcslen(out) + 16 >= outChars) {
        return FALSE;
    }
    wcscat(out, L"\\runtime\\");
    wcscat(out, MO_VERSION_STRING);
    return mo_ensure_dir_tree(out);
}

static BOOL existing_matches(const WCHAR *path, const BYTE *data, DWORD size)
{
    WIN32_FILE_ATTRIBUTE_DATA attr;
    HANDLE file;
    BYTE *buf;
    DWORD got = 0;
    BOOL same = FALSE;

    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &attr)) {
        return FALSE;
    }
    if (attr.nFileSizeHigh != 0 || attr.nFileSizeLow != size) {
        return FALSE;
    }
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
    if (buf) {
        if (ReadFile(file, buf, size, &got, NULL) && got == size) {
            same = fnv1a(buf, size) == fnv1a(data, size);
        }
        HeapFree(GetProcessHeap(), 0, buf);
    }
    CloseHandle(file);
    return same;
}

static BOOL extract_one(int resourceId, const WCHAR *name, const WCHAR *runtimeDir,
                        WCHAR *outPath, size_t outChars, MoLogFn log, void *ctx)
{
    HMODULE module = GetModuleHandleW(NULL);
    HRSRC res;
    HGLOBAL loaded;
    BYTE *data;
    DWORD size;
    WCHAR path[1024];
    WCHAR tmp[1024];
    HANDLE file;
    DWORD written = 0;
    BOOL ok;

    if (!mo_path_join(path, 1024, runtimeDir, name)) {
        return FALSE;
    }
    if (outPath && outChars) {
        wcsncpy(outPath, path, outChars - 1);
        outPath[outChars - 1] = 0;
    }

    res = FindResourceW(module, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!res) {
        mo_log(log, ctx, L"[资源] 缺少内嵌资源 %ls (ID %d)", name, resourceId);
        return FALSE;
    }
    size = SizeofResource(module, res);
    loaded = LoadResource(module, res);
    data = loaded ? (BYTE *)LockResource(loaded) : NULL;
    if (!data || size == 0) {
        mo_log(log, ctx, L"[资源] 读取内嵌资源 %ls 失败", name);
        return FALSE;
    }
    if (existing_matches(path, data, size)) {
        return TRUE;
    }

    mo_swprintf(tmp, 1024, L"%ls.tmp", path);
    file = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        mo_log(log, ctx, L"[资源] 无法写入 %ls (错误 %lu)", tmp, GetLastError());
        return FALSE;
    }
    ok = WriteFile(file, data, size, &written, NULL) && written == size;
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(tmp);
        mo_log(log, ctx, L"[资源] 写入 %ls 失败 (错误 %lu)", tmp, GetLastError());
        return FALSE;
    }
    if (!MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        mo_log(log, ctx, L"[资源] 替换 %ls 失败 (错误 %lu)", path, GetLastError());
        DeleteFileW(tmp);
        return FALSE;
    }
    /* Remove the read-only bit that some AV scanners leave behind. */
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    return TRUE;
}

BOOL payload_extract(WCHAR *payload64, size_t n64, WCHAR *payload32, size_t n32,
                     WCHAR *inject32, size_t nInject32, MoLogFn log, void *ctx)
{
    WCHAR dir[1024];
    BOOL ok = TRUE;

    if (!payload_runtime_dir(dir, 1024)) {
        mo_log(log, ctx, L"[资源] 无法创建运行时目录");
        return FALSE;
    }
    if (payload64 && n64) {
        payload64[0] = 0;
        ok = extract_one(IDR_PAYLOAD64, L"payload64.dll", dir, payload64, n64, log, ctx) && ok;
    }
    if (payload32 && n32) {
        payload32[0] = 0;
        ok = extract_one(IDR_PAYLOAD32, L"payload32.dll", dir, payload32, n32, log, ctx) && ok;
    }
    if (inject32 && nInject32) {
        inject32[0] = 0;
        ok = extract_one(IDR_INJECT32, L"Inject32.exe", dir, inject32, nInject32, log, ctx) && ok;
    }
    return ok;
}
