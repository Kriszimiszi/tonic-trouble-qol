/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Interface between the loader (winmm.dll) and the hot-reloadable core (TTQoL.dll).
   Bump CORE_API_VERSION whenever this file changes; the core then refuses a mismatched loader. */
#ifndef TTQOL_CORE_API_H
#define TTQOL_CORE_API_H

#include <stdint.h>

#define CORE_API_VERSION 4
#define CORE_STATE_BYTES 4096 /* loader-owned block the core keeps its state in; survives reloads */

/* A cdecl game function taking up to four 32-bit stack arguments (passing more than it reads is harmless:
   the caller removes them). The return value is EAX; functions returning a byte use its low 8 bits. */
typedef uint32_t(__cdecl *game_fn_t)(uint32_t a, uint32_t b, uint32_t c, uint32_t d);

typedef struct core_host {
    uint32_t version;                    /* CORE_API_VERSION */
    void (*log)(const char *fmt, ...);   /* writes a line to TTQoL.log */
    void *state;                         /* CORE_STATE_BYTES, zeroed at game start */
    uint32_t state_size;
    const char *game_dir;                /* folder of winmm.dll, TTQoL.dll and TTQoL.ini */
    const char *ini_path;                /* full path of TTQoL.ini */
    /* Detour the cdecl game function at addr, for the rest of the game session: every call then goes to the
       core's core_hook export (under the core lock). Only if its first sig_len bytes (at most 16) equal sig.
       Its first steal_len bytes (5..sig_len) must be whole instructions with no relative jumps or calls:
       they run from a copy when the original is called. Asking again for the same addr just returns 1.
       1 = hooked. */
    int (*hook_function)(uint32_t addr, const uint8_t *sig, uint32_t sig_len, uint32_t steal_len);
} core_host;

/* All called with the loader's core lock held, so never concurrently with each other. */
typedef int(__cdecl *core_init_t)(const core_host *host); /* reads the ini; 1 = ready */
typedef void(__cdecl *core_shutdown_t)(void);
typedef void(__cdecl *core_mouse_t)(long *mouse_state, int valid); /* once per game mouse read */
typedef void(__cdecl *core_view_t)(uint8_t *view); /* gameplay view block, right after the game copied it */
/* A function hooked through hook_function was called (game thread). args = its first four stack arguments;
   orig = the original function. Returns what the game function returns (call orig to keep its behaviour). */
typedef uint32_t(__cdecl *core_hook_t)(uint32_t addr, uint32_t *args, game_fn_t orig);

#endif
