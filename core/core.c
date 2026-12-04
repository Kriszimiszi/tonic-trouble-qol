/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * TTQoL.dll - the core of the Tonic Trouble QoL mod: runs the feature modules (modules/).
 *
 * Loaded by winmm.dll (the loader), which owns the hooks and swaps this DLL in while the game runs
 * whenever TTQoL.dll or TTQoL.ini in the game folder changes. The loader's state block, which survives
 * a swap, is shared out: each module gets its own slice, in the order of g_modules.
 * Contains no game code. See README.md.
 */
#include "module.h"

const core_host *g_host;

static const qol_module *const g_modules[] = {
    &camera_module,
    &controls_module,
    &menu_module,
    &hud_module,
    &vehicle_module,
};
#define MODULE_COUNT (sizeof g_modules / sizeof g_modules[0])
static int g_running[MODULE_COUNT];

int ini_int(const char *section, const char *key, int def)
{
    return GetPrivateProfileIntA(section, key, def, g_host->ini_path);
}

int game_hook(uint32_t addr, const uint8_t *sig, uint32_t sig_len, uint32_t steal_len)
{
    return g_host->hook_function && g_host->hook_function(addr, sig, sig_len, steal_len);
}

double ini_double(const char *section, const char *key, double def)
{
    char buf[64], defs[64];
    snprintf(defs, sizeof defs, "%g", def);
    GetPrivateProfileStringA(section, key, defs, buf, sizeof buf, g_host->ini_path);
    char *end;
    double v = strtod(buf, &end);
    return end == buf ? def : v;
}

#define SLICE_ALIGN 16u
static uint32_t slice_size(const qol_module *m) { return (m->state_bytes + SLICE_ALIGN - 1) & ~(SLICE_ALIGN - 1); }

__declspec(dllexport) int __cdecl core_init(const core_host *host)
{
    if (!host || host->version != CORE_API_VERSION || !host->ini_path)
        return 0;
    uint32_t total = 0;
    for (size_t i = 0; i < MODULE_COUNT; i++)
        total += slice_size(g_modules[i]);
    if (total > host->state_size)
        return 0;
    g_host = host;

    uint8_t *slice = (uint8_t *)host->state;
    for (size_t i = 0; i < MODULE_COUNT; i++) {
        const qol_module *m = g_modules[i];
        g_running[i] = 0;
        if (!ini_int(m->name, "Enabled", 1))
            tlog("%s: off (Enabled=0 in [%s])", m->name, m->name);
        else if (!m->init(slice))
            tlog("%s: failed to start", m->name);
        else
            g_running[i] = 1;
        slice += slice_size(m);
    }
    return 1;
}

__declspec(dllexport) void __cdecl core_shutdown(void)
{
    for (size_t i = 0; i < MODULE_COUNT; i++)
        if (g_running[i] && g_modules[i]->shutdown)
            g_modules[i]->shutdown();
}

__declspec(dllexport) void __cdecl core_mouse(long *mouse_state, int valid)
{
    for (size_t i = 0; i < MODULE_COUNT; i++)
        if (g_running[i] && g_modules[i]->mouse)
            g_modules[i]->mouse(mouse_state, valid);
}

__declspec(dllexport) uint32_t __cdecl core_hook(uint32_t addr, uint32_t *args, game_fn_t orig)
{
    uint32_t r;
    for (size_t i = 0; i < MODULE_COUNT; i++)
        if (g_running[i] && g_modules[i]->hook && g_modules[i]->hook(addr, args, orig, &r))
            return r;
    return orig(args[0], args[1], args[2], args[3]); /* no running module wants it: the game's own code */
}

__declspec(dllexport) void __cdecl core_view(uint8_t *view)
{
    for (size_t i = 0; i < MODULE_COUNT; i++)
        if (g_running[i] && g_modules[i]->view)
            g_modules[i]->view(view);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(inst);
    return TRUE;
}
