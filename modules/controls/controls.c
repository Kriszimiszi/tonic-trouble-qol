/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Controls module of the Tonic Trouble QoL mod: the left, right and middle mouse buttons can be bound in the
 * game's own Controls menu, like keys (for example right click for Look, left click to attack).
 *
 * The game's input engine already understands mouse buttons: an action that is one key is the keyword pair
 * {KeyPressed, key}, and {MousePressed, button} has the same size (the game's own menu actions use it).
 * Its Controls menu, its key names and its Current.cfg only know keys, so this module
 *  - lets the menu's "press a key" wait also take a mouse button, and writes {MousePressed, button};
 *  - names that binding in the menu ("R Mouse");
 *  - takes a left click only once the button has been let go since the wait began, so the click that chose the
 *    action in the menu is not taken as its binding (LeftMouse=0: the left button is never bound);
 *  - while the game saves or loads Current.cfg, turns each mouse binding back into the key the action had
 *    before, so the file stays exactly what the game expects (and still works without the mod). The mouse
 *    bindings themselves are kept next to it in TTQoL-controls.ini, written whenever the game saves.
 * No input is changed: the game reads the mouse itself.
 *
 * It also lets the movement keys scroll the dialogue text: the game's ScrollUp / ScrollDown actions only know the
 * arrow keys and the pad. Each gets a keyword list of its own, Or(its own keywords, ActionOn Down_Key / Up_Key), so
 * whatever key moves Ed forward / back also scrolls. The lists live in this module's state slice (it survives a
 * reload), and the game's own lists are put back when the module stops.
 *
 * And it stops the key that closes a dialogue from also making Ed jump: the game's EndDial follows Jump_Key and
 * Jump_Pad directly, and Ed jumps on Button_Jump, built from the same two. While a dialogue box is drawn, and
 * after it until the jump key / button is let go, Button_Jump gets a keyword list of this module's that is never
 * on: And(ActionOn Jump_Key, ActionOff Jump_Key), a list of valid keywords (Button_JumpOffWater refers to
 * Button_Jump, so it is not left empty).
 * Research: docs/research/03-controls-research.md, 07-dialogue-research.md.
 *
 * Runs inside TTQoL.dll (core/core.c). Settings: [Controls] in TTQoL.ini. Contains no game code.
 */
#include "module.h"

#define SECTION "Controls"

/* The game's input actions: see ADDR_ACTION_TABLE in module.h. */
#define KW_KEY_PRESSED    0xF006u /* + DirectInput key index */
#define KW_MOUSE_PRESSED  0xF020u /* + 3 left, 4 right, 5 middle, 6 other */
#define KW_OR             0xF002u /* + two operands */
#define KW_AND            0xF001u /* + two operands */
#define KW_ACTION_ON      0xF00Au /* + action pointer (a value keyword) */
#define KW_ACTION_OFF     0xF00Bu
#define KW_VALUE_FLAGS    0x00FF0000u

/* Controls menu and options file code (cdecl). Hooked only if the first bytes match. */
#define ADDR_REBIND  0x44A240u /* (action, mode): bind the key pressed this frame; 1 = done. mode 1 = swap clashes */
#define ADDR_KEYNAME 0x44A470u /* (action): name of its key for the menu (the menu copies the text) */
#define ADDR_SAVE    0x44A790u /* (file): write every action's key to Current.cfg */
#define ADDR_LOAD    0x44A8D0u /* (file): read them back; reads as many bytes as the action's keyword type needs */
static const uint8_t SIG_REBIND[] = {0x83, 0xEC, 0x0C, 0x8B, 0x44, 0x24, 0x10, 0x8B, 0x0D, 0x18, 0xE7, 0x93, 0x00};
static const uint8_t SIG_KEYNAME[] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x40, 0x04, 0x66, 0x8B, 0x08, 0x66, 0x81, 0xF9, 0x06, 0xF0};
static const uint8_t SIG_SAVE[] = {0x83, 0xEC, 0x08, 0x53, 0x56, 0xE8, 0x26, 0xF9, 0xFF, 0xFF};
static const uint8_t SIG_LOAD[] = {0x81, 0xEC, 0x04, 0x01, 0x00, 0x00, 0x53, 0x56, 0x57, 0xE8, 0x32, 0xF8, 0xFF, 0xFF};
/* (material, &out): asked just before the dialogue box is drawn, with the box's material [ADDR_BOX_MAT]; the HUD
   module hooks it too (07-dialogue-research.md). Only watched here. */
#define ADDR_BOX_QUERY 0x445AE0u
#define ADDR_BOX_MAT   0x4ED63Cu
static const uint8_t SIG_BOX_QUERY[] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x48, 0x48};
#define JUMP_HOLD_MS 150 /* a box drawn this recently counts as still open (the game draws it every frame) */

/* bindable buttons: index in DIMOUSESTATE.rgbButtons, the game's button code, the name shown in the menu
   (the game's own key names are at most 9 characters). Left comes last so the bits of the others stay as they
   were in the state slice. The menus keep their own left-click action (MenuLeftMouseButton), so a left binding
   only adds an action that also follows the button. */
static const struct {
    int di;
    uint16_t code;
    const char *name;
} BUTTONS[] = {
    {1, 4, "R Mouse"},
    {2, 5, "M Mouse"},
    {0, 3, "L Mouse"},
};
#define CODE_LEFT 3
#define NBUTTONS (int)(sizeof BUTTONS / sizeof BUTTONS[0])

#define FILE_NAME    "TTQoL-controls.ini"
#define FILE_SECTION "MouseBindings"
static char g_file[MAX_PATH];

#define STATE_MAGIC  0x43544C35u /* change when the meaning of a field changes */
#define MAX_BINDINGS 24

struct binding {
    uint32_t action;   /* entry in the game's action table */
    uint16_t fallback; /* the key it had before: what Current.cfg gets */
    uint16_t button;   /* the game's button code */
};
/* a scroll action with the movement key added: Or(its own keywords, ActionOn key) */
#define MAX_SCROLL_KW 24
struct scroll {
    uint32_t action;     /* the scroll action, while its list is ours */
    uint32_t orig_kw, orig_count;
    uint32_t kw[MAX_SCROLL_KW][2];
};
struct controls_state {
    uint32_t magic, size;
    struct binding b[MAX_BINDINGS];
    uint32_t n;
    int file_pending; /* read TTQoL-controls.ini once the game's action table exists */
    uint8_t held, pressed; /* bindable buttons held at the last mouse read / newly pressed at it (bit per BUTTONS) */
    struct scroll scroll[2];
    uint32_t jump_action, jump_kw, jump_count; /* Button_Jump and its own keyword list, while it is switched off */
    uint32_t jump_off_kw[5][2];                /* the never-on list it has meanwhile */
};
static struct controls_state *S;
/* The state slice had another layout (STATE_MAGIC changed). On a hot reload the new core starts before the old
   one stops, and the game's actions may still use keyword lists inside this slice that the old core puts back in
   its shutdown: so the slice is cleared only at the first call after that, not in init. Clearing it in init
   left ScrollUp / ScrollDown on zeroed keywords, and the game stopped ("Bad keyword"). */
static int g_reset_pending;

static void state_ready(void)
{
    if (!g_reset_pending)
        return;
    g_reset_pending = 0;
    memset(S, 0, sizeof *S);
    S->magic = STATE_MAGIC;
    S->size = sizeof *S;
    S->file_pending = 1;
}
static int g_scroll_keys; /* ScrollWithMoveKeys */
static int g_no_dial_jump; /* NoJumpOnDialogueClose */
static DWORD g_box_tick;   /* when the dialogue box was last drawn; 0 = not since loading */
static int g_left;         /* LeftMouse: the left button can be bound */
/* the menu's current "press a key" wait: its action, when it last asked, and whether the left button has been seen
   up since it began (only then is a left click a binding, not the click that chose the action) */
static uintptr_t g_wait_action;
static DWORD g_wait_tick;
static int g_left_armed;
#define WAIT_GAP_MS 250 /* the menu asks every frame; a longer gap means a new wait */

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

/* by its script name (+8), for actions the Controls menu doesn't list */
static uintptr_t action_by_script_name(const char *name)
{
    int ok = 1;
    uint32_t n = (uint32_t)rd32(ADDR_ACTION_COUNT, &ok);
    uintptr_t t = rd32(ADDR_ACTION_TABLE, &ok);
    if (!ok || !t || n > 4096)
        return 0;
    for (uint32_t i = 0; i < n; i++) {
        uintptr_t a = t + i * ACTION_STRIDE;
        uintptr_t s = rd32(a + 8, &ok);
        if (!ok)
            return 0;
        if (s && mem_ok(s, 16, READ_FLAGS) && lstrcmpiA((const char *)s, name) == 0)
            return a;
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

/* a button this module binds: named, and the left one only with LeftMouse */
static int bindable(uint16_t code) { return button_name(code) && (code != CODE_LEFT || g_left); }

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
        if (!bindable(S->b[i].button)) { /* LeftMouse was switched off: back on its key */
            if (k && k[0] == KW_MOUSE_PRESSED && k[4] == S->b[i].button)
                set_leaf(k, KW_KEY_PRESSED, S->b[i].fallback);
            tlog("controls: %s back on its key (LeftMouse=0)", config_name(S->b[i].action));
            drop(i--);
        } else if (k && k[0] == KW_KEY_PRESSED && k[4] == S->b[i].fallback)
            set_leaf(k, KW_MOUSE_PRESSED, S->b[i].button);
        else if (!k || k[0] != KW_MOUSE_PRESSED || k[4] != S->b[i].button) {
            tlog("controls: mouse binding of action %08lX dropped (changed by the game)", (unsigned long)S->b[i].action);
            drop(i--);
        }
    }
}

/* ------------------------------------------------------------------ */
/* scrolling the dialogue with the movement keys                        */
/* ------------------------------------------------------------------ */

static const struct {
    const char *action, *key;
} SCROLL[2] = {
    {"ScrollUp", "Down_Key"}, /* the game's ScrollUp is the down arrow, ScrollDown the up arrow */
    {"ScrollDown", "Up_Key"},
};

/* Give each scroll action our list (again, if the game rebuilt its actions). Once a frame. */
static void scroll_apply(void)
{
    for (int i = 0; i < 2; i++) {
        struct scroll *sc = &S->scroll[i];
        if (sc->action && mem_ok(sc->action, ACTION_STRIDE, READ_FLAGS) &&
            ((volatile uint32_t *)(uintptr_t)sc->action)[1] == (uint32_t)(uintptr_t)sc->kw)
            continue; /* still ours */
        uintptr_t a = action_by_script_name(SCROLL[i].action), key = action_by_script_name(SCROLL[i].key);
        if (!a || !key || !mem_ok(a, ACTION_STRIDE, WRITE_FLAGS))
            continue;
        volatile uint32_t *act = (volatile uint32_t *)a;
        uint32_t n = act[0];
        uintptr_t kw = act[1];
        if (n < 1 || n + 3 > MAX_SCROLL_KW || !mem_ok(kw, n * 8, READ_FLAGS))
            continue;
        sc->kw[0][0] = KW_OR;
        sc->kw[0][1] = 0;
        memcpy(sc->kw[1], (const void *)kw, n * 8);
        sc->kw[n + 1][0] = KW_ACTION_ON;
        sc->kw[n + 1][1] = 0;
        sc->kw[n + 2][0] = (uint32_t)key;
        sc->kw[n + 2][1] = KW_VALUE_FLAGS;
        sc->action = (uint32_t)a;
        sc->orig_kw = (uint32_t)kw;
        sc->orig_count = n;
        /* game thread (the mouse read): the game is not evaluating its actions meanwhile */
        act[1] = (uint32_t)(uintptr_t)sc->kw;
        act[0] = n + 3;
        tlog("controls: %s also follows %s", SCROLL[i].action, SCROLL[i].key);
    }
}

static void scroll_restore(void)
{
    for (int i = 0; i < 2; i++) {
        struct scroll *sc = &S->scroll[i];
        volatile uint32_t *act = (volatile uint32_t *)(uintptr_t)sc->action;
        if (act && mem_ok(sc->action, ACTION_STRIDE, WRITE_FLAGS) && act[1] == (uint32_t)(uintptr_t)sc->kw) {
            act[0] = sc->orig_count;
            act[1] = sc->orig_kw;
        }
        sc->action = 0;
    }
}

/* ------------------------------------------------------------------ */
/* no jump from the key that closes a dialogue                          */
/* ------------------------------------------------------------------ */

static int action_held(const char *script_name)
{
    uintptr_t a = action_by_script_name(script_name);
    return a && mem_ok(a, ACTION_STRIDE, READ_FLAGS) && *(volatile int32_t *)(a + 0x10) > 0;
}

static void jump_off(void)
{
    if (S->jump_action)
        return;
    uintptr_t a = action_by_script_name("Button_Jump"), key = action_by_script_name("Jump_Key");
    if (!a || !key || !mem_ok(a, ACTION_STRIDE, WRITE_FLAGS))
        return;
    volatile uint32_t *act = (volatile uint32_t *)a;
    if (!act[1] || !act[0])
        return;
    static const uint32_t codes[5] = {KW_AND, KW_ACTION_ON, 0, KW_ACTION_OFF, 0};
    for (int i = 0; i < 5; i++) {
        S->jump_off_kw[i][0] = codes[i] ? codes[i] : (uint32_t)key;
        S->jump_off_kw[i][1] = codes[i] ? 0 : KW_VALUE_FLAGS;
    }
    S->jump_kw = act[1];
    S->jump_count = act[0];
    S->jump_action = (uint32_t)a;
    /* game thread: the game is not evaluating its actions meanwhile */
    act[1] = (uint32_t)(uintptr_t)S->jump_off_kw;
    act[0] = 5;
}

static void jump_restore(void)
{
    volatile uint32_t *act = (volatile uint32_t *)(uintptr_t)S->jump_action;
    if (act && mem_ok(S->jump_action, ACTION_STRIDE, WRITE_FLAGS) && act[1] == (uint32_t)(uintptr_t)S->jump_off_kw) {
        act[0] = S->jump_count;
        act[1] = S->jump_kw;
    }
    S->jump_action = 0;
}

/* once a frame: let Ed jump again once no box has been drawn for a moment and the jump key and button are up */
static void jump_update(void)
{
    if (!S->jump_action)
        return;
    if (!g_no_dial_jump || (GetTickCount() - g_box_tick > JUMP_HOLD_MS && !action_held("Jump_Key") &&
                            !action_held("Jump_Pad")))
        jump_restore();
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
   the file was written, or is already on that button (this module's state was lost while the game kept the
   binding, e.g. a reload after an earlier module's state changed size). 0 = the game's action table isn't
   there yet. */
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
        int on_key = k && k[0] == KW_KEY_PRESSED && k[4] == fallback;
        int on_button = k && k[0] == KW_MOUSE_PRESSED && k[4] == button;
        if (on_button && !bindable((uint16_t)button)) { /* LeftMouse=0: the action goes back on its key */
            set_leaf(k, KW_KEY_PRESSED, (uint16_t)fallback);
            on_button = 0;
        }
        if (!bindable((uint16_t)button) || !(on_key || on_button) || find(a) >= 0 || S->n >= MAX_BINDINGS) {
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

    DWORD now = GetTickCount();
    int left_held = (S->held >> (NBUTTONS - 1)) & 1;
    if (a != g_wait_action || now - g_wait_tick > WAIT_GAP_MS) { /* a new wait */
        g_wait_action = a;
        g_left_armed = 0;
    }
    g_wait_tick = now;
    int left_ok = g_left_armed; /* seen up at an earlier call of this wait */
    if (!left_held)
        g_left_armed = 1;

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
        if ((S->pressed & (1u << j)) && bindable(BUTTONS[j].code) && (BUTTONS[j].code != CODE_LEFT || left_ok))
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
    state_ready();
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
    case ADDR_BOX_QUERY: {
        int ok = 1;
        if (g_no_dial_jump && args[0] == rd32(ADDR_BOX_MAT, &ok) && ok) {
            g_box_tick = GetTickCount();
            jump_off();
        }
        return 0; /* only watched */
    }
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
    state_ready();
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
    if (g_scroll_keys)
        scroll_apply();
    jump_update();
}

static int controls_init(void *state)
{
    S = (struct controls_state *)state;
    snprintf(g_file, sizeof g_file, "%s\\" FILE_NAME, g_host->game_dir);
    g_reset_pending = S->magic != STATE_MAGIC || S->size != sizeof *S;
    g_scroll_keys = ini_int(SECTION, "ScrollWithMoveKeys", 1);
    g_no_dial_jump = ini_int(SECTION, "NoJumpOnDialogueClose", 1);
    g_left = ini_int(SECTION, "LeftMouse", 1);
    g_box_tick = GetTickCount() - JUMP_HOLD_MS - 1;
    if (g_no_dial_jump && !game_hook(ADDR_BOX_QUERY, SIG_BOX_QUERY, sizeof SIG_BOX_QUERY, 7)) {
        tlog("controls: the game's dialogue box code is not as expected; closing a dialogue may still jump");
        g_no_dial_jump = 0;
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
    tlog("controls: %s mouse buttons can be bound in the game's Controls menu (%u bound now); "
         "ScrollWithMoveKeys %d, NoJumpOnDialogueClose %d", g_left ? "left, right and middle" : "right and middle",
         g_reset_pending ? 0u : S->n, g_scroll_keys, g_no_dial_jump);
    return 1;
}

/* Hand the game plain keys while no copy of this module is running (between reloads, or Enabled=0 next). */
static void controls_shutdown(void)
{
    if (g_reset_pending)
        return; /* never started on this slice: nothing of ours is in the game */
    to_keys();
    scroll_restore();
    jump_restore();
}

const qol_module controls_module = {
    "Controls", sizeof(struct controls_state), controls_init, controls_shutdown, controls_mouse, NULL, controls_hook,
};
