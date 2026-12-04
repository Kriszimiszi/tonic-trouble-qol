/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Menu module of the Tonic Trouble QoL mod: on the Load Save screen the save's name gets an arrow on each side,
 * so it is clear that Left / Right switch between saves.
 *
 * The screen's three procedures (show the current save, next, previous) each pick a save from the game's list
 * and pass its name to the menu's "set text" routine. While one of them runs, this module hands that routine
 * the name with arrows around it instead. Only the text on screen changes: the save list, the chosen save and
 * the name the game keeps for loading are untouched.
 *
 * The menu font is made of small 3D letters. It has no '<' (it draws '>'), but its '(' and ')' look like
 * arrows, so those are used. Each letter has its own material and its own wobble; once a frame the two arrows
 * are given the colour of the menu's unselected items (yellow) and keep wobbling, while the name's letters are
 * held still, like the screen's title.
 *
 * Runs inside TTQoL.dll (core/core.c). Settings: [Menu] in TTQoL.ini. Contains no game code.
 * Research: docs/research/05-load-save-menu-research.md.
 */
#include "module.h"

#define SECTION "Menu"

/* Load Save screen procedures (cdecl: text object, ...). Hooked only if the first bytes match. */
#define ADDR_SAVE_FIRST 0x432890u /* show the current player's save (or the first one) */
#define ADDR_SAVE_NEXT  0x432940u /* Right: next save, wrapping round */
#define ADDR_SAVE_PREV  0x4329D0u /* Left: previous save, wrapping round */
#define ADDR_SET_TEXT   0x44DBB0u /* (text object, string): the menus' "set text"; copies the string in */
static const uint8_t SIG_SAVE_FIRST[] = {0xA1, 0xD0, 0x26, 0x8C, 0x00, 0x56, 0x57, 0x8B, 0x08, 0x89, 0x0D, 0x88, 0x43, 0x8F, 0x00};
static const uint8_t SIG_SAVE_NEXT[] = {0xA1, 0x88, 0x43, 0x8F, 0x00, 0x56, 0x85, 0xC0, 0x57, 0x74, 0x77, 0x8B, 0x00};
static const uint8_t SIG_SAVE_PREV[] = {0xA1, 0x88, 0x43, 0x8F, 0x00, 0x56, 0x85, 0xC0, 0x57, 0x74, 0x79, 0x8B, 0x40, 0x04};
static const uint8_t SIG_SET_TEXT[] = {0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0x46, 0x04, 0xF6, 0xC4, 0x02, 0x74, 0x21};

#define ADDR_CUR_SAVE   0x8F4388u /* the save entry on screen: +0xC -> its name */
#define ADDR_TEXT_TABLE 0x51C8F0u /* -> text structs, by handle */
#define TEXT_DYNAMIC    0x200u    /* text object flag: its text can be set (the routine does nothing otherwise) */
/* Text struct: +0 -> buffer, +4 -> per-letter records, +0x14 -> per-letter materials. */
#define TEXT_LETTERS    0x04u
#define TEXT_MATERIALS  0x14u
#define LETTER_WOBBLE   0xB8u /* per axis x, y, z: {scale, speed, limit, 0}; {1, 0, 0, 0} = still */
/* The menu's letter style for unselected items (yellow); +0x20 = its material. */
#define ADDR_STYLE_NORMAL 0x51C840u
#define STYLE_MATERIAL    0x20u

static struct {
    int arrows;
} cfg;

static int g_in_save_proc; /* depth: inside one of the screen's procedures */
static int g_logged_cap;
static uint32_t g_handle;  /* text handle of the name box; 0 = none yet */
static char g_shown[72];   /* what was put there, with arrows */

static uintptr_t text_struct(uint32_t handle)
{
    int ok = 1;
    uintptr_t table = rd32(ADDR_TEXT_TABLE, &ok);
    if (!ok || !table || handle > 0x10000)
        return 0;
    uintptr_t t = rd32(table + handle * 4, &ok);
    return (ok && mem_ok(t, 0x18, READ_FLAGS)) ? t : 0;
}

/* The text handle in a text object; 0 if it isn't one whose text can be set. */
static uint32_t text_handle(uintptr_t obj)
{
    int ok = 1;
    if (!mem_ok(obj, 8, READ_FLAGS) || !(*(volatile uint32_t *)(obj + 4) & TEXT_DYNAMIC))
        return 0;
    uint32_t h = (uint32_t)rd32(rd32(obj, &ok), &ok);
    return ok ? h : 0;
}

/* Room in the text's buffer, in characters. The struct starts with pointers to the buffer and to the
   per-letter data the game keeps right after it, so the gap between them is the buffer's size. 0 if unsure. */
static int text_room(uintptr_t t)
{
    int ok = 1;
    uintptr_t buf = rd32(t, &ok);
    uintptr_t after = rd32(t + 4, &ok);
    if (!ok || after <= buf + 1 || after - buf > 64 || !mem_ok(buf, after - buf, WRITE_FLAGS))
        return 0;
    return (int)(after - buf) - 1; /* keep the terminating zero inside */
}

#define MAX_LETTERS 16
static uint32_t g_spring[MAX_LETTERS][12]; /* each letter's wobble as last seen running (before it was stilled) */
static uint8_t g_have_spring[MAX_LETTERS];

/* Letter i's wobble spring (12 words), or NULL. */
static volatile uint32_t *letter_spring(uintptr_t t, int i)
{
    int ok = 1;
    uintptr_t recs = rd32(t + TEXT_LETTERS, &ok);
    uintptr_t rec = ok ? rd32(recs + (uintptr_t)i * 4, &ok) : 0;
    return (ok && rec && mem_ok(rec + LETTER_WOBBLE, 48, WRITE_FLAGS)) ? (volatile uint32_t *)(rec + LETTER_WOBBLE) : NULL;
}

/* A spring that is running: its limit isn't 0 (a still letter's is). */
static int running(volatile uint32_t *w) { return w[2] != 0; }

/* Letter i of text t: still. Keeps a copy of its wobble first, to give the arrows. */
static void still_letter(uintptr_t t, int i)
{
    volatile uint32_t *w = letter_spring(t, i);
    if (!w)
        return;
    if (running(w) && i < MAX_LETTERS) {
        for (int k = 0; k < 12; k++)
            g_spring[i][k] = w[k];
        g_have_spring[i] = 1;
    }
    static const float still[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    for (int k = 0; k < 12; k++)
        w[k] = ((const uint32_t *)still)[k];
}

/* Letter i of text t: yellow, and wobbling (with letter `from`'s wobble if it was stilled). */
static void arrow_letter(uintptr_t t, int i, int from, uint32_t material)
{
    int ok = 1;
    uintptr_t mats = rd32(t + TEXT_MATERIALS, &ok);
    if (ok && mats && mem_ok(mats + (uintptr_t)i * 4, 4, WRITE_FLAGS))
        *(volatile uint32_t *)(mats + (uintptr_t)i * 4) = material;
    volatile uint32_t *w = letter_spring(t, i);
    if (w && !running(w) && from >= 0 && from < MAX_LETTERS && g_have_spring[from])
        for (int k = 0; k < 12; k++)
            w[k] = g_spring[from][k];
}

/* Once a frame (the game restyles the whole name when the menu's selection changes). The arrows get the
   wobble the letters next to them had before they were stilled, in case an earlier copy of this module stilled them. */
static void menu_frame(long *mouse_state, int valid)
{
    (void)mouse_state;
    (void)valid;
    if (!cfg.arrows || !g_handle)
        return;
    uintptr_t t = text_struct(g_handle);
    int ok = 1;
    uintptr_t buf = t ? rd32(t, &ok) : 0;
    int n = (int)strlen(g_shown);
    if (!ok || !buf || n < 2 || !mem_ok(buf, (size_t)n + 1, READ_FLAGS) || memcmp((const void *)buf, g_shown, (size_t)n + 1)) {
        g_handle = 0; /* the box shows something else now */
        return;
    }
    uint32_t material = (uint32_t)rd32(ADDR_STYLE_NORMAL + STYLE_MATERIAL, &ok);
    if (!ok || !material || !mem_ok(material, 4, READ_FLAGS))
        return;
    for (int i = 1; i < n - 1; i++)
        still_letter(t, i);
    arrow_letter(t, 0, 1, material);
    arrow_letter(t, n - 1, n - 2, material);
}

static int menu_hook(uint32_t addr, uint32_t *args, game_fn_t orig, uint32_t *ret)
{
    switch (addr) {
    case ADDR_SAVE_FIRST:
    case ADDR_SAVE_NEXT:
    case ADDR_SAVE_PREV:
        g_in_save_proc++;
        *ret = orig(args[0], args[1], args[2], args[3]);
        g_in_save_proc--;
        return 1;
    case ADDR_SET_TEXT: {
        if (!g_in_save_proc || !cfg.arrows)
            return 0;
        /* only the current save's name: anything else this procedure might show stays as it is */
        int ok = 1;
        uintptr_t entry = rd32(ADDR_CUR_SAVE, &ok);
        uintptr_t name = entry ? rd32(entry + 0xC, &ok) : 0;
        if (!ok || !name || args[1] != name || !mem_ok(name, 1, READ_FLAGS))
            return 0;
        uint32_t handle = text_handle(args[0]);
        uintptr_t t = handle ? text_struct(handle) : 0;
        int room = t ? text_room(t) : 0;
        if (!g_logged_cap) {
            tlog("menu: Load Save name box holds %d characters", room);
            g_logged_cap = 1;
        }
        int len = (int)strnlen((const char *)name, 64);
        if (len + 4 <= room)
            snprintf(g_shown, sizeof g_shown, "( %s )", (const char *)name);
        else if (len + 2 <= room)
            snprintf(g_shown, sizeof g_shown, "(%s)", (const char *)name);
        else
            return 0; /* too long for arrows: show it as the game does */
        *ret = orig(args[0], (uint32_t)(uintptr_t)g_shown, args[2], args[3]);
        g_handle = handle;
        return 1;
    }
    }
    return 0;
}

static int menu_init(void *state)
{
    (void)state;
    cfg.arrows = ini_int(SECTION, "SaveArrows", 1);
    g_in_save_proc = 0;
    g_logged_cap = 0;
    g_handle = 0;
    int ok = game_hook(ADDR_SET_TEXT, SIG_SET_TEXT, sizeof SIG_SET_TEXT, 5) &&
             game_hook(ADDR_SAVE_FIRST, SIG_SAVE_FIRST, sizeof SIG_SAVE_FIRST, 5) &&
             game_hook(ADDR_SAVE_NEXT, SIG_SAVE_NEXT, sizeof SIG_SAVE_NEXT, 5) &&
             game_hook(ADDR_SAVE_PREV, SIG_SAVE_PREV, sizeof SIG_SAVE_PREV, 5);
    if (!ok) {
        tlog("menu: the game's Load Save screen code is not as expected; no arrows");
        return 0;
    }
    tlog("menu: SaveArrows=%d", cfg.arrows);
    return 1;
}

const qol_module menu_module = {
    "Menu", 0, menu_init, NULL, menu_frame, NULL, menu_hook,
};
