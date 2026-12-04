/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Interface between the loader (winmm.dll) and the hot-reloadable core (TTQoL.dll).
   Bump CORE_API_VERSION whenever this file changes; the core then refuses a mismatched loader. */
#ifndef TTQOL_CORE_API_H
#define TTQOL_CORE_API_H

#include <stdint.h>

#define CORE_API_VERSION 2
#define CORE_STATE_BYTES 4096 /* loader-owned block the core keeps its state in; survives reloads */

typedef struct core_host {
    uint32_t version;                    /* CORE_API_VERSION */
    void (*log)(const char *fmt, ...);   /* writes a line to TTQoL.log */
    void *state;                         /* CORE_STATE_BYTES, zeroed at game start */
    uint32_t state_size;
    const char *game_dir;                /* folder of winmm.dll, TTQoL.dll and TTQoL.ini */
    const char *ini_path;                /* full path of TTQoL.ini */
} core_host;

/* All called with the loader's core lock held, so never concurrently with each other. */
typedef int(__cdecl *core_init_t)(const core_host *host); /* reads the ini; 1 = ready */
typedef void(__cdecl *core_shutdown_t)(void);
typedef void(__cdecl *core_mouse_t)(long *mouse_state, int valid); /* once per game mouse read */
typedef void(__cdecl *core_view_t)(uint8_t *view); /* gameplay view block, right after the game copied it */

#endif
