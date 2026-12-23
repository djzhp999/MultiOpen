/*
 * Thin wrapper around MinHook used by all hook modules.
 */
#include "payload.h"
#include <MinHook.h>

BOOL mo_hook_install(void **original, LPVOID detour, HMODULE module, const char *name)
{
    FARPROC target;
    MH_STATUS status;

    if (!module || !original || !detour || !name) {
        return FALSE;
    }
    target = GetProcAddress(module, name);
    if (!target) {
        return FALSE;
    }

    status = MH_CreateHook((LPVOID)target, detour, original);
    if (status != MH_OK) {
        return FALSE;
    }
    status = MH_EnableHook((LPVOID)target);
    return status == MH_OK;
}
