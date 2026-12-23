/*
 * MultiOpen payload internal header.
 *
 * The payload is compiled without the C runtime (see build/Makefile), so it
 * only relies on the Win32 imports that every Windows process already has:
 * ntdll, kernel32 and (optionally) user32.
 */
#ifndef MO_PAYLOAD_H
#define MO_PAYLOAD_H

#include <windows.h>
#include <stddef.h>
#include "../common/protocol.h"

/* Minimal definitions so the payload does not depend on winternl.h / ntdll.lib. */
typedef LONG MO_NTSTATUS;

typedef struct _MO_UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} MO_UNICODE_STRING;

typedef struct _MO_OBJECT_ATTRIBUTES {
    ULONG                  Length;
    HANDLE                 RootDirectory;
    MO_UNICODE_STRING     *ObjectName;
    ULONG                  Attributes;
    PVOID                  SecurityDescriptor;
    PVOID                  SecurityQualityOfService;
} MO_OBJECT_ATTRIBUTES;

typedef struct _MO_IO_STATUS_BLOCK {
    union {
        MO_NTSTATUS Status;
        PVOID       Pointer;
    };
    ULONG_PTR Information;
} MO_IO_STATUS_BLOCK;

typedef struct _MO_CLIENT_ID {
    HANDLE UniqueProcess;
    HANDLE UniqueThread;
} MO_CLIENT_ID;

#define MO_KEY_VALUE_PARTIAL_INFORMATION 0

#define MO_MAX_WNAME 512
#define MO_MAX_STRONG_SUFFIXES 8
#define MO_MAX_SUFFIX_CHARS 31

typedef struct _MO_STATE {
    DWORD  hooks;
    WCHAR  group[32];
    WCHAR  suffix[40];                       /* "_G<group>" */
    WCHAR  hideName[260];                    /* image file name to hide from enumeration */
    WCHAR  strongSuffixes[MO_MAX_STRONG_SUFFIXES][MO_MAX_SUFFIX_CHARS + 1];
    int    strongSuffixCount;
    BOOL   diagEnabled;
    BOOL   diagEnvSeen;
    WCHAR  diagMapName[64];
    PVOID  diagView;
    WCHAR  selfPath[600];              /* full path of this payload DLL */
    DWORD  childPids[32];              /* child processes we injected into */
    volatile LONG childPidCount;
} MO_STATE;

extern MO_STATE g_mo;

/* util.c */
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
size_t mo_wcslen(const WCHAR *s);
int    mo_wcsicmp(const WCHAR *a, const WCHAR *b);
int    mo_wcsnicmp(const WCHAR *a, const WCHAR *b, size_t n);
void   mo_strcpy(WCHAR *dst, const WCHAR *src, size_t maxChars);
void   mo_strcat(WCHAR *dst, const WCHAR *src, size_t maxChars);
const WCHAR *mo_wcschr(const WCHAR *s, WCHAR c);
void   mo_load_config(void);
void   mo_build_suffix(void);
void   mo_format_u32(ULONG value, WCHAR *buf, size_t bufChars);
int    mo_role_uint(ULONG value, WCHAR *buf, size_t bufChars);

/* util.c: environment helpers / child tracking */
LPVOID mo_env_with_overrides(LPVOID envBlock);
void   mo_note_child_pid(DWORD pid);
BOOL   mo_is_child_pid(DWORD pid);

/* payload.c */
BOOL mo_rewrite_object_attrs(const MO_OBJECT_ATTRIBUTES *in, MO_OBJECT_ATTRIBUTES *out,
                             MO_UNICODE_STRING *us, WCHAR *buf, DWORD bufChars);
BOOL mo_name_has_strong_suffix(const WCHAR *name);
BOOL mo_ends_with_suffix(const WCHAR *name);
BOOL mo_starts_with_ci(const WCHAR *s, const WCHAR *prefix);
const WCHAR *mo_basename(const WCHAR *path);

/* diag.c */
void mo_diag_init(void);
void mo_diag_record(ULONG hookId, const WCHAR *name, LONG status);

/* hook_framework.c */
BOOL mo_hook_install(void **original, LPVOID detour, HMODULE module, const char *name);

/* hook modules */
BOOL mo_install_named_hooks(void);
BOOL mo_install_file_hooks(void);
BOOL mo_install_reg_hooks(void);
BOOL mo_install_proc_hooks(void);
BOOL mo_install_win_hooks(void);
BOOL mo_install_create_hooks(void);

#endif /* MO_PAYLOAD_H */
