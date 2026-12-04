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

/* the game addresses the Controls module hooks */
#define ADDR_REBIND  0x44A240u
#define ADDR_KEYNAME 0x44A470u
#define ADDR_SAVE    0x44A790u

/* outside the game nothing is really hooked; the test calls core_hook itself */
static int test_hook_function(uint32_t addr, const uint8_t *sig, uint32_t sig_len, uint32_t steal_len)
{
    (void)addr, (void)sig, (void)sig_len, (void)steal_len;
    return 1;
}

/* a fake game action in the game's layout: keyword count, keywords, script name, Current.cfg name, state */
static uint32_t g_kw[4] = {0xF006, 0, 23, 0x00FF0000}; /* {KeyPressed, I} */
static uint32_t g_action[7];
static uint32_t g_seen[2];

static uint32_t __cdecl fake_sum(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return a + b + c + d; }
static uint32_t __cdecl fake_no_key(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    (void)a, (void)b, (void)c, (void)d;
    return 0; /* the game's menu: no key pressed this frame */
}
static uint32_t __cdecl fake_save(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    (void)a, (void)b, (void)c, (void)d;
    g_seen[0] = g_kw[0];
    g_seen[1] = g_kw[2];
    return 1;
}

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
    core_hook_t hook = (core_hook_t)GetProcAddress(m, "core_hook");
    core_view_t view = (core_view_t)GetProcAddress(m, "core_view");
    if (!init || !shutdown || !mouse || !hook || !view) {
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

    /* a game function no module handles is passed through to the original */
    uint32_t a4[4] = {1, 2, 3, 4};
    if (hook(0x401000, a4, fake_sum) != 10) {
        printf("FAIL: core_hook did not pass an unhandled function through\n");
        return 0;
    }

    /* Controls module, on a fake one-key action (the game's layout; key 23 = I) */
    long none[4] = {0, 0, 0, 0}, right[4] = {0, 0, 0, 0};
    ((unsigned char *)right)[13] = 0x80; /* rgbButtons[1] */
    uint32_t args[4] = {(uint32_t)(uintptr_t)g_action, 1, 0, 0};
    if (!expect_kept) {
        long left[4] = {0, 0, 0, 0};
        ((unsigned char *)left)[12] = 0x80; /* rgbButtons[0] */
        mouse(none, 1);
        mouse(left, 1); /* the left click that chose the action starts the wait: not a binding */
        if ((hook(ADDR_REBIND, args, fake_no_key) & 0xFF) == 1 || g_kw[0] != 0xF006) {
            printf("FAIL: the menu click that started the wait was bound\n");
            return 0;
        }
        mouse(none, 1);
        hook(ADDR_REBIND, args, fake_no_key);
        mouse(left, 1); /* let go, then a left click: bound */
        if ((hook(ADDR_REBIND, args, fake_no_key) & 0xFF) != 1 || g_kw[0] != 0xF020 || g_kw[2] != 3) {
            printf("FAIL: left click was not bound (keywords %X %X)\n", g_kw[0], g_kw[2]);
            return 0;
        }
        const char *lname = (const char *)(uintptr_t)hook(ADDR_KEYNAME, args, fake_no_key);
        if (!lname || strcmp(lname, "L Mouse") != 0) {
            printf("FAIL: menu name of the left binding is %s\n", lname ? lname : "(null)");
            return 0;
        }
        mouse(none, 1);
        mouse(right, 1); /* right click while the menu waits for a key: replaces the left binding */
        if ((hook(ADDR_REBIND, args, fake_no_key) & 0xFF) != 1 || g_kw[0] != 0xF020 || g_kw[2] != 4) {
            printf("FAIL: right click was not bound (keywords %X %X)\n", g_kw[0], g_kw[2]);
            return 0;
        }
    } else {
        mouse(none, 1);
        if (g_kw[0] != 0xF020 || g_kw[2] != 4) {
            printf("FAIL: mouse binding not back after the reload (keywords %X %X)\n", g_kw[0], g_kw[2]);
            return 0;
        }
    }
    const char *name = (const char *)(uintptr_t)hook(ADDR_KEYNAME, args, fake_no_key);
    if (!name || strcmp(name, "R Mouse") != 0) {
        printf("FAIL: menu name of the binding is %s\n", name ? name : "(null)");
        return 0;
    }
    g_seen[0] = g_seen[1] = 0;
    hook(ADDR_SAVE, args, fake_save);
    if (g_seen[0] != 0xF006 || g_seen[1] != 23 || g_kw[0] != 0xF020 || g_kw[2] != 4) {
        printf("FAIL: save saw %X %X (want the key F006 17), after it %X %X\n", g_seen[0], g_seen[1], g_kw[0], g_kw[2]);
        return 0;
    }

    unsigned char block[0x58] = {0};
    view(block);
    shutdown();
    FreeLibrary(m);
    return 1;
}

/* A reload where the Controls module lost its state (an earlier module's state changed size) while the game
   kept the mouse binding: it must take the binding back from TTQoL-controls.ini, so saving still converts it. */
static int lost_state_run(const char *path, const core_host *host)
{
    memset(g_state, 0, sizeof g_state);
    g_kw[0] = 0xF020, g_kw[2] = 4; /* still on the right button in the game */
    HMODULE m = LoadLibraryA(path);
    core_init_t init = m ? (core_init_t)GetProcAddress(m, "core_init") : NULL;
    core_shutdown_t shutdown = m ? (core_shutdown_t)GetProcAddress(m, "core_shutdown") : NULL;
    core_mouse_t mouse = m ? (core_mouse_t)GetProcAddress(m, "core_mouse") : NULL;
    core_hook_t hook = m ? (core_hook_t)GetProcAddress(m, "core_hook") : NULL;
    if (!init || !shutdown || !mouse || !hook || !init(host)) {
        printf("FAIL: core did not load\n");
        return 0;
    }
    long none[4] = {0, 0, 0, 0};
    mouse(none, 1);
    uint32_t args[4] = {(uint32_t)(uintptr_t)g_action, 1, 0, 0};
    g_seen[0] = g_seen[1] = 0;
    hook(ADDR_SAVE, args, fake_save);
    int ok = g_seen[0] == 0xF006 && g_seen[1] == 23 && g_kw[0] == 0xF020 && g_kw[2] == 4;
    if (!ok)
        printf("FAIL: binding not taken back: save saw %X %X, after it %X %X\n", g_seen[0], g_seen[1], g_kw[0], g_kw[2]);
    shutdown();
    FreeLibrary(m);
    return ok;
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
    core_host host = {CORE_API_VERSION, test_log, g_state, sizeof g_state, dir, ini, test_hook_function};
    g_action[0] = 2;
    g_action[1] = (uint32_t)(uintptr_t)g_kw;
    g_action[2] = (uint32_t)(uintptr_t)"Camera_Key";
    g_action[3] = (uint32_t)(uintptr_t)"Camera_Key";
    /* the game's action table pointer and count, at their addresses in the game, holding the fake action */
    uint32_t *table = (uint32_t *)VirtualAlloc((void *)0x93E000, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (table) {
        *(uint32_t *)0x93EDE8 = 1;
        *(uint32_t *)0x93EDEC = (uint32_t)(uintptr_t)g_action;
    } else {
        printf("  (game action table address not free here: the file part of the Controls test is skipped)\n");
    }

    printf("first load:\n");
    if (!run(argv[1], &host, 0))
        return 1;
    printf("second load (hot reload):\n");
    g_kept = 0;
    if (!run(argv[1], &host, 1))
        return 1;
    if (table) {
        printf("third load (Controls state lost, binding kept in the game):\n");
        if (!lost_state_run(argv[1], &host))
            return 1;
    }

    core_host bad = host;
    bad.version = CORE_API_VERSION + 1;
    HMODULE m = LoadLibraryA(argv[1]);
    core_init_t init = (core_init_t)GetProcAddress(m, "core_init");
    if (init(&bad)) {
        printf("FAIL: core accepted a wrong interface version\n");
        return 1;
    }
    FreeLibrary(m);
    char written[MAX_PATH]; /* the Controls module's file, written by the save above */
    snprintf(written, sizeof written, "%s\\TTQoL-controls.ini", dir);
    DeleteFileA(written);
    printf("PASS\n");
    return 0;
}
