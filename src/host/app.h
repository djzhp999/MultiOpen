/*
 * MultiOpen host shared declarations.
 */
#ifndef MO_APP_H
#define MO_APP_H

#include <windows.h>
#include <stddef.h>
#include "../common/protocol.h"

#define MO_VERSION_STRING L"0.1.6"

#define MO_MAX_TARGETS    32
#define MO_MAX_INSTANCES  64
#define MO_MAX_ERRORS     16

#define MO_ERROR_TEXT_LEN 256
#define MO_DEFAULT_STABILIZE_MS 800

/* Error codes from design document section 5.3. */
#define MO_E_EXE_NOT_FOUND      1001
#define MO_E_BAD_PE              1002
#define MO_E_INJECT_FAILED       1003
#define MO_E_LOADLIBRARY_ZERO    1004
#define MO_E_EXITED_FAST         1005
#define MO_E_RESIDUAL_INSTANCE   1006
#define MO_E_UWP_UNSUPPORTED     1007

#define MO_E_PAYLOAD_MISSING     1008
#define MO_E_HELPER_FAILED       1009
#define MO_E_PROCESS_ENUM_FAILED 1010
#define MO_E_SPAWN_FAILED        1011

typedef enum _LaunchMode {
    MODE_RACE = 0,
    MODE_ISOLATED = 1,
    MODE_BOTH = 2,
    MODE_INJECT = 3,
    MODE_COUNT
} LaunchMode;

typedef struct _HookSettings {
    BOOL namedObjects;
    BOOL fileStrongMode;
    BOOL registry;
    BOOL denyTerminate;
    BOOL hideFromEnum;
    BOOL windowHook;
    WCHAR strongSuffixes[256];
} HookSettings;

typedef struct _TargetConfig {
    WCHAR name[128];
    WCHAR exePath[1024];
    WCHAR workDir[1024];
    WCHAR args[2048];
    LaunchMode mode;
    HookSettings hooks;
    BOOL diag;
    int count;
} TargetConfig;

typedef struct _AppConfig {
    int version;            /* config schema version; see MO_CONFIG_VERSION */
    int targetCount;
    TargetConfig targets[MO_MAX_TARGETS];
} AppConfig;

typedef struct _LaunchReport {
    LaunchMode mode;
    int requested;
    int succeeded;
    int failed;
    int count;
    DWORD pids[MO_MAX_INSTANCES];
    WCHAR errors[MO_MAX_ERRORS][MO_ERROR_TEXT_LEN];
    int errorCount;
} LaunchReport;

typedef void (*MoLogFn)(void *ctx, const WCHAR *line);

/* Runtime state shared by UI, CLI and app_launch. */
typedef struct _MoAppState {
    AppConfig cfg;
    WCHAR configPath[1024];
    HANDLE job;                 /* Job with KILL_ON_JOB_CLOSE; NULL when none. */
    BOOL launching;
} MoAppState;

extern MoAppState g_app;

/* ---- util.c ---- */
void   mo_format_u32(ULONG value, WCHAR *buf, size_t bufChars);
int    mo_swprintf(WCHAR *buf, size_t count, const WCHAR *fmt, ...);
const WCHAR *mo_path_basename(const WCHAR *path);
void   mo_path_dirname(const WCHAR *path, WCHAR *out, size_t outChars);
BOOL   mo_path_join(WCHAR *out, size_t outChars, const WCHAR *a, const WCHAR *b);
BOOL   mo_file_exists(const WCHAR *path);
BOOL   mo_dir_exists(const WCHAR *path);
BOOL   mo_ensure_dir_tree(const WCHAR *path);
BOOL   mo_recursive_delete(const WCHAR *path);
BOOL   mo_get_appdata_dir(WCHAR *out, size_t outChars);
BOOL   mo_get_localappdata_dir(WCHAR *out, size_t outChars);
void   mo_sanitize_name(const WCHAR *in, WCHAR *out, size_t outChars);
void   mo_trim(WCHAR *s);
BOOL   mo_parse_u32(const WCHAR *s, DWORD *out);
BOOL   mo_contains_ci(const WCHAR *haystack, const WCHAR *needle);

/* ---- log.c ---- */
void   mo_log(MoLogFn log, void *ctx, const WCHAR *fmt, ...);
void   log_console(void *ctx, const WCHAR *line);
void   log_console_line(const WCHAR *line);
void   report_error(LaunchReport *rep, const WCHAR *fmt, ...);

/* ---- config.c ---- */
void   app_config_path(WCHAR *out, size_t outChars);
BOOL   config_load(AppConfig *cfg, const WCHAR *path, MoLogFn log, void *ctx);
BOOL   config_save(const AppConfig *cfg, const WCHAR *path, MoLogFn log, void *ctx);
TargetConfig target_default(void);
void   target_defaults_from_exe(TargetConfig *t, const WCHAR *exePath);
BOOL   config_upsert(AppConfig *cfg, const TargetConfig *t);

/* ---- env.c ---- */
typedef struct _EnvOverride {
    const WCHAR *name;
    const WCHAR *value;
} EnvOverride;

WCHAR *env_build(const EnvOverride *overrides, int count);

/* ---- process.c ---- */
int    find_processes_by_name(const WCHAR *exePath, DWORD *pids, int maxPids);
BOOL   process_module_loaded(DWORD pid, const WCHAR *dllPath);
BOOL   pe_machine(const WCHAR *path, WORD *machine);

/* ---- inject.c ---- */
DWORD  inject_dll_into_process(HANDLE process, DWORD pid, const WCHAR *dllPath, DWORD *winErr);
BOOL   run_inject32(HANDLE job, const WCHAR *helperPath, const WCHAR *exePath,
                    const WCHAR *workDir, const WCHAR *payload32, WCHAR *envBlock,
                    DWORD *outPid, WCHAR *errText, size_t errChars, MoLogFn log, void *ctx);

/* ---- payload.c ---- */
BOOL   payload_extract(WCHAR *payload64, size_t n64, WCHAR *payload32, size_t n32,
                       WCHAR *inject32, size_t nInject32, MoLogFn log, void *ctx);
BOOL   payload_runtime_dir(WCHAR *out, size_t outChars);

/* ---- app.c ---- */
DWORD  hooks_to_mask(const HookSettings *h);
BOOL   app_launch(const TargetConfig *t, int count, int stabilizeMs, BOOL bindJob,
                  LaunchReport *rep, MoLogFn log, void *ctx);
void   app_stop_all(MoLogFn log, void *ctx);
BOOL   app_isolation_root(const TargetConfig *t, WCHAR *out, size_t outChars);
BOOL   app_instance_dir(const TargetConfig *t, int index, WCHAR *out, size_t outChars);
void   app_reset_isolated(const TargetConfig *t, MoLogFn log, void *ctx);

/* ---- cli.c ---- */
int    cli_main(int argc, WCHAR **argv);

/* ---- ui.c ---- */
int    ui_main(HINSTANCE instance, int showCmd);

#endif /* MO_APP_H */
