/*
 * MultiOpen shared constants: environment variable names, hook bit mask and
 * the shared-memory diagnostic record layout.
 *
 * Keep this file free of compiler-specific packing: every field is 32-bit so
 * the layout is identical for x86 and x64 payloads and the x64 host.
 */
#ifndef MO_PROTOCOL_H
#define MO_PROTOCOL_H

#include <windows.h>

/* Environment variables read by the payload. */
#define MO_ENV_GROUP           L"ProcessGroup"
#define MO_ENV_HOOKS           L"MultiOpenHooks"
#define MO_ENV_STRONG_SUFFIXES L"MultiOpenStrongSuffixes"
#define MO_ENV_HIDE_NAME       L"MultiOpenHideName"
#define MO_ENV_DIAG            L"MultiOpenDiag"
#define MO_ENV_DIAG_MAP        L"MultiOpenDiagMap"

/* Shared memory object name used for diagnostics: "Local\\MultiOpenDiag_<pid>". */
#define MO_DIAG_MAP_PREFIX     L"MultiOpenDiag_"

/* Hook switches (bit mask stored in MultiOpenHooks as hex). */
#define MO_HOOK_NAMED_OBJECTS  0x0001u
#define MO_HOOK_FILE_STRONG    0x0002u
#define MO_HOOK_REGISTRY       0x0004u
#define MO_HOOK_DENY_TERMINATE 0x0008u
#define MO_HOOK_HIDE_FROM_ENUM 0x0010u
#define MO_HOOK_WINDOW         0x0020u
#define MO_HOOK_ALL            0x003Fu

/* Diagnostics shared-memory layout. */
#define MO_DIAG_MAGIC          0x4D4F4447u /* 'G','D','O','M' */
#define MO_DIAG_VERSION        1u
#define MO_DIAG_SLOTS          512
#define MO_DIAG_NAME_CHARS     160
#define MO_DIAG_HEADER_SIZE    4096
#define MO_DIAG_RECORD_SIZE    (28 + MO_DIAG_NAME_CHARS * 2)
#define MO_DIAG_MAP_SIZE       (MO_DIAG_HEADER_SIZE + MO_DIAG_SLOTS * MO_DIAG_RECORD_SIZE)

typedef struct _MO_DIAG_HEADER {
    ULONG Magic;
    ULONG Version;
    volatile LONG WriteIndex;
    volatile LONG Dropped;
    ULONG Reserved[5];
    BYTE  Padding[MO_DIAG_HEADER_SIZE - 36];
} MO_DIAG_HEADER;

typedef struct _MO_DIAG_RECORD {
    ULONG TimestampLow;
    ULONG TimestampHigh;
    ULONG ProcessId;
    ULONG ThreadId;
    ULONG HookId;
    LONG  Status;
    ULONG Commit;                 /* WriteIndex slot number + 1 once record is complete. */
    WCHAR Name[MO_DIAG_NAME_CHARS];
} MO_DIAG_RECORD;

/* Hook identifiers used in diagnostic records. */
enum {
    MO_HOOKID_NT_CREATE_MUTANT = 1,
    MO_HOOKID_NT_OPEN_MUTANT,
    MO_HOOKID_NT_CREATE_EVENT,
    MO_HOOKID_NT_OPEN_EVENT,
    MO_HOOKID_NT_CREATE_SEMAPHORE,
    MO_HOOKID_NT_OPEN_SEMAPHORE,
    MO_HOOKID_NT_CREATE_SECTION,
    MO_HOOKID_NT_OPEN_SECTION,
    MO_HOOKID_NT_CREATE_TIMER,
    MO_HOOKID_NT_OPEN_TIMER,
    MO_HOOKID_NT_CREATE_NAMED_PIPE_FILE,
    MO_HOOKID_NT_CREATE_FILE,
    MO_HOOKID_NT_OPEN_FILE,
    MO_HOOKID_NT_CREATE_KEY,
    MO_HOOKID_NT_OPEN_KEY,
    MO_HOOKID_NT_OPEN_KEY_EX,
    MO_HOOKID_NT_OPEN_PROCESS,
    MO_HOOKID_NT_QUERY_SYSTEM_INFORMATION,
    MO_HOOKID_FIND_WINDOW_W,
    MO_HOOKID_FIND_WINDOW_A,
    MO_HOOKID_FIND_WINDOW_EX_W,
    MO_HOOKID_FIND_WINDOW_EX_A,
    MO_HOOKID_CREATE_WINDOW_EX_W,
    MO_HOOKID_CREATE_WINDOW_EX_A,
    MO_HOOKID_REGISTER_CLASS_EX_W,
    MO_HOOKID_REGISTER_CLASS_EX_A,
    MO_HOOKID_CREATE_PROCESS_W,
    MO_HOOKID_CREATE_PROCESS_A
};

#endif /* MO_PROTOCOL_H */
