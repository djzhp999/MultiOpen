/*
 * MultiOpen host entry point.
 *
 * The executable is a GUI-subsystem binary so that double-clicking it opens
 * the window without a console flash. Passing --cli attaches to the parent
 * console (or uses redirected standard handles) and runs the command line
 * interface instead.
 */
#include "app.h"
#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, PWSTR cmdLine, int showCmd)
{
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL cli = FALSE;
    int rc = 0;

    (void)prev;
    (void)cmdLine;

    app_config_path(g_app.configPath, 1024);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (_wcsicmp(argv[i], L"--cli") == 0 || _wcsicmp(argv[i], L"-cli") == 0) {
                cli = TRUE;
            }
        }
    }

    if (cli) {
        rc = cli_main(argc, argv);
    } else {
        rc = ui_main(instance, showCmd);
    }

    if (argv) {
        LocalFree(argv);
    }
    return rc;
}
