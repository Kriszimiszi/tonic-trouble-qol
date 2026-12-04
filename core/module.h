/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The interface every feature module implements, and the helpers the core gives all modules.
   To add a module: write modules/<name>/<name>.c defining a `const qol_module <name>_module`,
   declare it below and add it to g_modules in core/core.c. build.ps1 compiles every .c file under modules\. */
#ifndef TTQOL_MODULE_H
#define TTQOL_MODULE_H

#include "common.h"
#include "core_api.h"

/* ---- helpers from core/core.c ---- */
extern const core_host *g_host;
#define tlog(...) g_host->log(__VA_ARGS__)
int ini_int(const char *section, const char *key, int def);        /* from TTQoL.ini */
double ini_double(const char *section, const char *key, double def);
/* Detour a game function for the rest of the session (see hook_function in core_api.h); calls to it then
   reach every running module's hook. Call from init. 1 = hooked. */
int game_hook(uint32_t addr, const uint8_t *sig, uint32_t sig_len, uint32_t steal_len);

/* ---- the game's input actions (docs/research/02-camera-memory-map.md section 8) ----
   A table of [ADDR_ACTION_COUNT] entries of ACTION_STRIDE bytes at [ADDR_ACTION_TABLE]: +0 keyword count,
   +4 -> keywords (8 bytes each: a 16-bit code or value, then flags), +8 script name, +0xC name in Current.cfg
   (only for actions the Controls menu can change), +0x10 state (frames held, negative = released),
   +0x14 analog value, +0x18 byte: 1 = evaluated every frame. An action with no keywords (+4 = NULL) is never on. */
#define ADDR_ACTION_COUNT 0x93EDE8u
#define ADDR_ACTION_TABLE 0x93EDECu
#define ACTION_STRIDE     0x1Cu

/* ---- a module ---- */
typedef struct qol_module {
    const char *name;     /* its TTQoL.ini section and log name, e.g. "Camera" */
    uint32_t state_bytes; /* size of its slice of the loader's state block (survives hot reload) */
    /* (Re)start after a load or reload: read settings, check the state slice (zeroed at game start;
       keep a magic + size in it to notice a layout change). 1 = running. */
    int (*init)(void *state);
    void (*shutdown)(void);                      /* before this copy of the core is unloaded */
    void (*mouse)(long *mouse_state, int valid); /* once per game mouse read (game thread); may be NULL */
    void (*view)(uint8_t *view);                 /* gameplay view block, just copied by the game; may be NULL */
    /* A game function hooked with game_hook was called (game thread). Return 1 if this module handled it
       (with *ret = the function's return value; call orig to run the game's own code), 0 to pass it on.
       may be NULL */
    int (*hook)(uint32_t addr, uint32_t *args, game_fn_t orig, uint32_t *ret);
} qol_module;

/* All modules, in call order. A module is skipped when its section has Enabled=0. */
extern const qol_module camera_module;
extern const qol_module controls_module;
extern const qol_module menu_module;
extern const qol_module hud_module;
extern const qol_module vehicle_module;

#endif
