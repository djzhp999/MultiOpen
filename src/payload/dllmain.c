/*
 * Payload DLL entry point.
 *
 * Hooks are installed synchronously in DLL_PROCESS_ATTACH. The host creates
 * the target with CREATE_SUSPENDED, injects this DLL and only then resumes the
 * main thread, so the hooks are active before the target executes a single
 * instruction of its own.
 *
 * The DLL is linked without the C runtime; mo_dll_entry is the raw entry point
 * passed to the linker (see build/Makefile).
 */
#include "payload.h"
#include <MinHook.h>

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    (void)instance;

    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        mo_load_config();

        /* Safety default: without ProcessGroup the payload does nothing. */
        if (g_mo.group[0] != 0 && g_mo.hooks != 0) {
            GetModuleFileNameW(instance, g_mo.selfPath, 600);
            g_mo.selfPath[599] = 0;
            mo_build_suffix();
            mo_diag_init();

            if (MH_Initialize() == MH_OK) {
                /* Propagate the payload into every child process created by
                 * the target so the whole tree shares the same object names. */
                mo_install_create_hooks();
                if (g_mo.hooks & MO_HOOK_NAMED_OBJECTS) {
                    mo_install_named_hooks();
                }
                if (g_mo.hooks & (MO_HOOK_NAMED_OBJECTS | MO_HOOK_FILE_STRONG)) {
                    /* Also handles the client side of named pipes when
                     * namedObjects is enabled. */
                    mo_install_file_hooks();
                }
                if (g_mo.hooks & MO_HOOK_REGISTRY) {
                    mo_install_reg_hooks();
                }
                if (g_mo.hooks & (MO_HOOK_DENY_TERMINATE | MO_HOOK_HIDE_FROM_ENUM)) {
                    mo_install_proc_hooks();
                }
                if (g_mo.hooks & MO_HOOK_WINDOW) {
                    mo_install_win_hooks();
                }
                /* Keep the trampolines alive for the whole process lifetime. */
            }
        }
    }
    return TRUE;
}

BOOL WINAPI mo_dll_entry(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    return DllMain(instance, reason, reserved);
}
