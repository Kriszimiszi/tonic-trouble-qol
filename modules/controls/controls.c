/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Controls module of the Tonic Trouble QoL mod: the right and middle mouse buttons can be bound in the game's
 * own Controls menu, like keys (for example right click for Look).
 *
 * The game's input engine already understands mouse buttons: an action that is one key is the keyword pair
 * {KeyPressed, key}, and {MousePressed, button} has the same size (the game's own menu actions use it).
 * Its Controls menu, its key names and its Current.cfg only know keys, so this module
 *  - lets the menu's "press a key" wait also take a mouse button, and writes {MousePressed, button};
 *  - names that binding in the menu ("R Mouse");
 *  - while the game saves or loads Current.cfg, turns each mouse binding back into the key the action had
 *    before, so the file stays exactly what the game expects (and still works without the mod). The mouse
 *    bindings themselves are kept next to it in TTQoL-controls.ini, written whenever the game saves.
 * No input is changed: the game reads the mouse itself.
 *
 * Runs inside TTQoL.dll (core/core.c). Settings: [Controls] in TTQoL.ini. Contains no game code.
 */
#include "module.h"

#define SECTION "Controls"

/* The game's input actions: a table of [ADDR_ACTION_COUNT] entries of ACTION_STRIDE bytes at
   [ADDR_ACTION_TABLE]: +0 keyword count, +4 -> keywords (8 bytes each: a 16-bit code or value, then flags),
   +8 script name, +0xC name in Current.cfg (only for actions the Controls menu can change), +0x10 state. */
#define ADDR_ACTION_COUNT 0x93EDE8u
#define ADDR_ACTION_TABLE 0x93EDECu
#define ACTION_STRIDE     0x1Cu
#define KW_KEY_PRESSED    0xF006u /* + DirectInput key index */
#define KW_MOUSE_PRESSED  0xF020u /* + 3 left, 4 right, 5 middle, 6 other */

/* Controls menu and options file code (cdecl). Hooked only if the first bytes match. */
#define ADDR_REBIND  0x44A240u /* (action, mode): bind the key pressed this frame; 1 = done. mode 1 = swap clashes */
#define ADDR_KEYNAME 0x44A470u /* (action): name of its key for the menu (the menu copies the text) */
#define ADDR_SAVE    0x44A790u /* (file): write every action's key to Current.cfg */
#define ADDR_LOAD    0x44A8D0u /* (file): read them back; reads as many bytes as the action's keyword type needs */
static const uint8_t SIG_REBIND[] = {0x83, 0xEC, 0x0C, 0x8B, 0x44, 0x24, 0x10, 0x8B, 0x0D, 0x18, 0xE7, 0x93, 0x00};
static const uint8_t SIG_KEYNAME[] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x40, 0x04, 0x66, 0x8B, 0x08, 0x66, 0x81, 0xF9, 0x06, 0xF0};
static const uint8_t SIG_SAVE[] = {0x83, 0xEC, 0x08, 0x53, 0x56, 0xE8, 0x26, 0xF9, 0xFF, 0xFF};
static const uint8_t SIG_LOAD[] = {0x81, 0xEC, 0x04, 0x01, 0x00, 0x00, 0x53, 0x56, 0x57, 0xE8, 0x32, 0xF8, 0xFF, 0xFF};

/* bindable buttons: index in DIMOUSESTATE.rgbButtons, the game's button code, the name shown in the menu
   (the game's own key names are at most 9 characters). The left button is left to the menus. */
static const struct {
    int di;
    uint16_t code;
    const char *name;
} BUTTONS[] = {
    {1, 4, "R Mouse"},
    {2, 5, "M Mouse"},
};
#define NBUTTONS (int)(sizeof BUTTONS / sizeof BUTTONS[0])

#define FILE_NAME    "TTQoL-controls.ini"
#define FILE_SECTION "MouseBindings"
static char g_file[MAX_PATH];

#define STATE_MAGIC  0x43544C31u /* change when the meaning of a field changes */
#define MAX_BINDINGS 24

struct binding {
    uint32_t action;   /* entry in the game's action table */
    uint16_t fallback; /* the key it had before: what Current.cfg gets */
    uint16_t button;   /* the game's button code */
};
struct controls_state {
    uint32_t magic, size;
    struct binding b[MAX_BINDINGS];
    uint32_t n;
    int file_pending; /* read TTQoL-controls.ini once the game's action table exists */
    uint8_t held, pressed; /* bindable buttons held at the last mouse read / newly pressed at it (bit per BUTTONS) */
};
static struct controls_state *S;

/* ------------------------------------------------------------------ */
/* the game's action table                                              */
/* ------------------------------------------------------------------ */

/* the keyword pair of a one-key action, {KeyPressed, key} or {MousePressed, button}: [0] = code, [4] = value */
static volatile uint16_t *leaf(uintptr_t a)
{
    if (!mem_ok(a, ACTION_STRIDE, READ_FLAGS) || *(volatile uint32_t *)a != 2)
        return NULL;
    uintptr_t kw = *(volatile uint32_t *)(a + 4);
    if (!mem_ok(kw, 16, WRITE_FLAGS))
        return NULL;
    volatile uint16_t *k = (volatile uint16_t *)kw;
    return (k[0] == KW_KEY_PRESSED || k[0] == KW_MOUSE_PRESSED) ? k : NULL;
}

/* its name in Current.cfg; NULL for actions the Controls menu can't change */
static const char *config_name(uintptr_t a)
{
    if (!mem_ok(a, ACTION_STRIDE, READ_FLAGS))
        return NULL;
    uintptr_t s = *(volatile uint32_t *)(a + 0xC);
    return (s && mem_ok(s, 2, READ_FLAGS)) ? (const char *)s : NULL;
}

static uintptr_t action_by_name(const char *name)
{
    int ok = 1;
    uint32_t n = (uint32_t)rd32(ADDR_ACTION_COUNT, &ok);
    uintptr_t t = rd32(ADDR_ACTION_TABLE, &ok);
    if (!ok || !t || n > 4096)
        return 0;
    for (uint32_t i = 0; i < n; i++) {
        const char *s = config_name(t + i * ACTION_STRIDE);
        if (s && lstrcmpiA(s, name) == 0)
            return t + i * ACTION_STRIDE;
    }
    return 0;
}

static const char *button_name(uint16_t code)
{
    for (int i = 0; i < NBUTTONS; i++)
        if (BUTTONS[i].code == code)
            return BUTTONS[i].name;
    return NULL;
}

static int find(uintptr_t a)
{
    for (uint32_t i = 0; i < S->n; i++)
        if (S->b[i].action == a)
            return (int)i;
    return -1;
}

static void drop(int i) { S->b[i] = S->b[--S->n]; }

static void set_leaf(volatile uint16_t *k, uint16_t code, uint16_t value)
{
    k[4] = value;
    k[0] = code;
}

/* Every mouse binding as its fallback key: the form Current.cfg and the game's own menu code expect. */
static void to_keys(void)
{
    for (uint32_t i = 0; i < S->n; i++) {
        volatile uint16_t *k = leaf(S->b[i].action);
        if (k && k[0] == KW_MOUSE_PRESSED)
            set_leaf(k, KW_KEY_PRESSED, S->b[i].fallback);
    }
}

/* Every mouse binding back as the button. Drops a binding the game has changed meanwhile. */
static void to_mouse(void)
{
    for (int i = 0; i < (int)S->n; i++) {
        volatile uint16_t *k = leaf(S->b[i].action);
        if (k && k[0] == KW_KEY_PRESSED && k[4] == S->b[i].fallback)
            set_leaf(k, KW_MOUSE_PRESSED, S->b[i].button);
        else if (!k || k[0] != KW_MOUSE_PRESSED || k[4] != S->b[i].button) {
            tlog("controls: mouse binding of action %08lX dropped (changed by the game)", (unsigned long)S->b[i].action);
            drop(i--);
        }
    }
}

/* ------------------------------------------------------------------ */
/* TTQoL-controls.ini                                                   */
/* ------------------------------------------------------------------ */

static void save_file(void)
{
    WritePrivateProfileStringA(FILE_SECTION, NULL, NULL, g_file); /* empty the section */
    for (uint32_t i = 0; i < S->n; i++) {
        const char *name = config_name(S->b[i].action);
        if (!name)
            continue;
        char v[32];
        snprintf(v, sizeof v, "%u,%u", S->b[i].button, S->b[i].fallback);
        if (!WritePrivateProfileStringA(FILE_SECTION, name, v, g_file))
            tlog("controls: could not write %s (error %lu)", g_file, GetLastError());
    }
    tlog("controls: game saved its controls; %u mouse binding(s) kept in " FILE_NAME, S->n);
}

/* Replace the mouse bindings with the file's. Each applies only if its action still has the key it had when
   the file was written. 0 = the game's action table isn't there yet. */
static int apply_file(void)
{
    int ok = 1;
    if (!rd32(ADDR_ACTION_COUNT, &ok) || !rd32(ADDR_ACTION_TABLE, &ok) || !ok)
        return 0;
    to_keys();
    S->n = 0;
    char buf[4096];
    DWORD len = GetPrivateProfileSectionA(FILE_SECTION, buf, sizeof buf, g_file);
    for (char *p = buf; len && *p; p += strlen(p) + 1) {
        char *eq = strchr(p, '=');
        unsigned button, fallback;
        if (!eq || sscanf(eq + 1, "%u,%u", &button, &fallback) != 2)
            continue;
        *eq = 0;
        uintptr_t a = action_by_name(p);
        volatile uint16_t *k = a ? leaf(a) : NULL;
        if (!button_name((uint16_t)button) || !k || k[0] != KW_KEY_PRESSED || k[4] != fallback ||
            S->n >= MAX_BINDINGS) {
            tlog("controls: %s=%s not applied (action's key is now %u)", p, eq + 1, k ? k[4] : 0);
            *eq = '=';
            continue;
        }
        struct binding *b = &S->b[S->n++];
        b->action = (uint32_t)a;
        b->fallback = (uint16_t)fallback;
        b->button = (uint16_t)button;
        set_leaf(k, KW_MOUSE_PRESSED, b->button);
        tlog("controls: %s on %s", p, button_name(b->button));
        *eq = '=';
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* hooked game code                                                     */
/* ------------------------------------------------------------------ */

/* The menu waits for a key for action a: called once a frame until it returns 1. */
static uint32_t rebind(uint32_t *args, game_fn_t orig)
{
    uintptr_t a = args[0];
    int mode = (int)(args[1] & 0xFF);
    volatile uint16_t *k = leaf(a);
    int i = k ? find(a) : -1;
    if (i >= 0 && k[0] == KW_MOUSE_PRESSED)
        set_leaf(k, KW_KEY_PRESSED, S->b[i].fallback); /* the game's code only knows keys */

    uint32_t r = orig(args[0], args[1], args[2], args[3]);
    if ((r & 0xFF) == 1) { /* a key was pressed: the game bound it */
        if (i >= 0) {
            tlog("controls: %s back on a key", config_name(a));
            drop(i);
        }
        return r;
    }

    uint16_t code = 0;
    for (int j = 0; j < NBUTTONS && !code; j++)
        if (S->pressed & (1u << j))
            code = BUTTONS[j].code;
    if (!code || !k || k[0] != KW_KEY_PRESSED || !config_name(a)) {
        if (i >= 0 && k)
            set_leaf(k, KW_MOUSE_PRESSED, S->b[i].button);
        return r;
    }
    S->pressed = 0;

    uint16_t fallback = k[4]; /* its key, or for a mouse binding the key it had before */
    uint16_t old_button = i >= 0 ? S->b[i].button : 0;
    int j = -1;
    for (uint32_t x = 0; x < S->n; x++)
        if (S->b[x].button == code && S->b[x].action != a)
            j = (int)x;
    if (j >= 0 && mode == 2) { /* the game's 'refuse clashes' mode */
        if (i >= 0)
            set_leaf(k, KW_MOUSE_PRESSED, S->b[i].button);
        return r;
    }
    if (j >= 0 && mode == 1) { /* swap, as the game does for keys: the other action takes this one's binding */
        volatile uint16_t *o = leaf(S->b[j].action);
        uint16_t other_fallback = S->b[j].fallback;
        tlog("controls: %s takes %s's old binding", config_name(S->b[j].action), config_name(a));
        if (old_button) {
            S->b[j].button = old_button;
            S->b[j].fallback = fallback;
            if (o)
                set_leaf(o, KW_MOUSE_PRESSED, old_button);
        } else {
            if (o)
                set_leaf(o, KW_KEY_PRESSED, fallback);
            drop(j); /* i < 0 here, so no index moves under it */
        }
        fallback = other_fallback;
    }
    if (i < 0) {
        if (S->n >= MAX_BINDINGS) {
            tlog("controls: too many mouse bindings");
            return r;
        }
        i = (int)S->n++;
        S->b[i].action = (uint32_t)a;
    }
    S->b[i].button = code;
    S->b[i].fallback = fallback;
    set_leaf(k, KW_MOUSE_PRESSED, code);
    tlog("controls: %s bound to %s (key %u kept for Current.cfg)", config_name(a), button_name(code), fallback);
    return (r & ~0xFFu) | 1;
}

static int controls_hook(uint32_t addr, uint32_t *args, game_fn_t orig, uint32_t *ret)
{
    switch (addr) {
    case ADDR_REBIND:
        *ret = rebind(args, orig);
        return 1;
    case ADDR_KEYNAME: {
        volatile uint16_t *k = leaf(args[0]);
        const char *name = (k && k[0] == KW_MOUSE_PRESSED) ? button_name(k[4]) : NULL;
        if (!name)
            return 0;
        *ret = (uint32_t)(uintptr_t)name;
        return 1;
    }
    case ADDR_SAVE:
        to_keys();
        *ret = orig(args[0], args[1], args[2], args[3]);
        save_file();
        to_mouse();
        return 1;
    case ADDR_LOAD:
        to_keys(); /* so the game reads each action's value with the size it wrote it */
        *ret = orig(args[0], args[1], args[2], args[3]);
        apply_file();
        S->file_pending = 0;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the module                                                           */
/* ------------------------------------------------------------------ */

static void controls_mouse(long *mouse_state, int valid)
{
    uint8_t held = 0;
    if (valid && mouse_state) {
        const uint8_t *btn = (const uint8_t *)mouse_state + 12; /* DIMOUSESTATE.rgbButtons */
        for (int j = 0; j < NBUTTONS; j++)
            if (btn[BUTTONS[j].di] & 0x80)
                held |= (uint8_t)(1u << j);
    }
    S->pressed = held & (uint8_t)~S->held;
    S->held = held;
    if (S->file_pending && apply_file())
        S->file_pending = 0;
    to_mouse(); /* after a reload: the previous core turned them into keys while it shut down */
}

static int controls_init(void *state)
{
    S = (struct controls_state *)state;
    snprintf(g_file, sizeof g_file, "%s\\" FILE_NAME, g_host->game_dir);
    if (S->magic != STATE_MAGIC || S->size != sizeof *S) {
        memset(S, 0, sizeof *S);
        S->magic = STATE_MAGIC;
        S->size = sizeof *S;
        S->file_pending = 1;
    }
    /* All four or none: a mouse binding must never reach the game's save or load code unconverted. */
    int ok = game_hook(ADDR_REBIND, SIG_REBIND, sizeof SIG_REBIND, 7) &&
             game_hook(ADDR_KEYNAME, SIG_KEYNAME, sizeof SIG_KEYNAME, 7) &&
             game_hook(ADDR_SAVE, SIG_SAVE, sizeof SIG_SAVE, 5) &&
             game_hook(ADDR_LOAD, SIG_LOAD, sizeof SIG_LOAD, 6);
    if (!ok) {
        tlog("controls: the game's Controls menu code is not as expected; mouse buttons can't be bound");
        return 0;
    }
    tlog("controls: right and middle mouse buttons can be bound in the game's Controls menu (%u bound now)", S->n);
    return 1;
}

/* Hand the game plain keys while no copy of this module is running (between reloads, or Enabled=0 next). */
static void controls_shutdown(void) { to_keys(); }

const qol_module controls_module = {
    "Controls", sizeof(struct controls_state), controls_init, controls_shutdown, controls_mouse, NULL, controls_hook,
};
