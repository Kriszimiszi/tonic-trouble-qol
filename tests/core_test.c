/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Offline smoke test for the core, TTQoL.dll: loads it twice like the loader's hot reload does,
   checks every module keeps its state across the reload, and calls the per-frame entry points outside
   the game (no game memory, so they must just bail out safely). Usage: core_test.exe <TTQoL.dll> */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "core_api.h"

static int g_kept;
static char g_last[512];

static void test_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last, sizeof g_last, fmt, ap);
    va_end(ap);
    printf("  log: %s\n", g_last);
    if (strstr(g_last, "state kept"))
        g_kept = 1;
}

static unsigned char g_state[CORE_STATE_BYTES];

static int run(const char *path, const core_host *host, int expect_kept)
{
    HMODULE m = LoadLibraryA(path);
    if (!m) {
        printf("FAIL: LoadLibrary %s (%lu)\n", path, GetLastError());
        return 0;
    }
    core_init_t init = (core_init_t)GetProcAddress(m, "core_init");
    core_shutdown_t shutdown = (core_shutdown_t)GetProcAddress(m, "core_shutdown");
    core_mouse_t mouse = (core_mouse_t)GetProcAddress(m, "core_mouse");
    core_view_t view = (core_view_t)GetProcAddress(m, "core_view");
    if (!init || !shutdown || !mouse || !view) {
        printf("FAIL: missing export\n");
        return 0;
    }
    if (!init(host)) {
        printf("FAIL: core_init refused\n");
        return 0;
    }
    if (expect_kept && !g_kept) {
        printf("FAIL: state was not kept across the reload\n");
        return 0;
    }
    long ms[4] = {5, -3, 0, 0};
    for (int i = 0; i < 100; i++)
        mouse(ms, 1);
    mouse(NULL, 0);
    unsigned char block[0x58] = {0};
    view(block);
    shutdown();
    FreeLibrary(m);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: core_test <TTQoL.dll>\n");
        return 2;
    }
    char dir[MAX_PATH];
    GetTempPathA(MAX_PATH, dir);
    char ini[MAX_PATH]; /* not there: every setting takes its default */
    snprintf(ini, sizeof ini, "%sTTQoL-test-missing.ini", dir);
    core_host host = {CORE_API_VERSION, test_log, g_state, sizeof g_state, dir, ini};

    printf("first load:\n");
    if (!run(argv[1], &host, 0))
        return 1;
    printf("second load (hot reload):\n");
    g_kept = 0;
    if (!run(argv[1], &host, 1))
        return 1;

    core_host bad = host;
    bad.version = CORE_API_VERSION + 1;
    HMODULE m = LoadLibraryA(argv[1]);
    core_init_t init = (core_init_t)GetProcAddress(m, "core_init");
    if (init(&bad)) {
        printf("FAIL: core accepted a wrong interface version\n");
        return 1;
    }
    FreeLibrary(m);
    printf("PASS\n");
    return 0;
}
