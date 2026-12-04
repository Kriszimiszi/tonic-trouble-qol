/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * HUD module of the Tonic Trouble QoL mod: keeps the on-screen HUD (Ed's head, health, arrows...) in the
 * screen's corners at any aspect ratio.
 *
 * The HUD is a small 3D scene drawn in its own full-screen viewport through a fixed camera. It was laid out for
 * 4:3. Tonic Trouble Fix widens every camera's horizontal field of view to the screen (keeping the vertical
 * one), so on a wider screen the HUD keeps its 4:3 spots and ends up pulled in from the sides.
 *
 * Each object the game sends to that viewport is moved sideways in camera space, just for that draw, by the
 * width the screen gained at its depth (less EdgeInset): left of centre moves left, right moves right, so it
 * keeps its distance from its own edge. Sizes do not change. At 4:3 nothing moves.
 *
 * The HUD elements and the game's text (dialogue boxes, captions) are all drawn the same way, glyph by glyph,
 * and not in reading order (all of one letter, then the next). So objects are grouped into rows (the same
 * depth and height on screen), and a row into clusters: neighbours closer than CLUSTER_GAP. An object moves only
 * if its cluster, as drawn in the previous frame, lies wholly outside the middle (CenterZone). A line of text is
 * one cluster through the middle, so it stays whole; a HUD element is a cluster in a corner, even when the Esc
 * menu's text shares its row. An object not drawn at all in the previous frame (a HUD item that just appeared,
 * such as the Look mode camera icon) is not drawn in its first frame if it is outside the middle, so it doesn't
 * flash at its 4:3 spot before moving; one that was drawn but elsewhere (moved, or a letter shared with another
 * line) stays put for that frame.
 *
 * Runs inside TTQoL.dll (core/core.c). Settings: [HUD] in TTQoL.ini. Contains no game code.
 * Research: docs/research/06-hud-research.md.
 * Dialogue box: docs/research/07-dialogue-research.md.
 */
#include "module.h"

#define SECTION "HUD"

/* (viewport attributes, object, flags, ...): sends one object to a viewport with the current matrix. */
#define ADDR_SEND_OBJECT 0x4460C0u
static const uint8_t SIG_SEND_OBJECT[] = {0x8B, 0x44, 0x24, 0x08, 0x83, 0xEC, 0x08, 0x66, 0x81, 0x38, 0xC4, 0x09};

/* (?, letter, ...): draws one text glyph through ADDR_SEND_OBJECT; the only caller of it for text */
#define ADDR_TEXT_LETTER 0x4CEDA0u
static const uint8_t SIG_TEXT_LETTER[] = {0x8B, 0x44, 0x24, 0x08, 0x56, 0x50, 0xE8};

#define ADDR_CUR_MATRIX  0x93E2A4u /* -> current object matrix (world), top of the game's matrix stack */
#define ADDR_DEVICES     0x93E2C0u /* -> device structs by index; device +0x6C + 4*viewport -> viewport attributes */
#define ADDR_DEVICE_ID   0x8BE064u /* word: the game's display device */
#define ADDR_HUD_VP_ID   0x8BE0CCu /* word: the HUD viewport */
/* What the engine runs each frame: the menu screens (title, options...) draw their 3D letters through the same
   viewport, so the HUD is only moved while the game itself runs. The in-game (Esc) menu is drawn over the game
   with the HUD still showing, and has a cursor that slides between its items: while it is up, objects that were
   moved in play before, at the same spot, are moved (the HUD; the list survives a hot reload). The menu's arrow is
   a free cursor the game keeps inside the 4:3 area; it gets a smooth version of the HUD's move: none up to
   MENU_RAMP_IN (past the menu's own text), growing to the full move at MENU_RAMP_OUT (where the HUD's side items
   start), so over a HUD item it sits where that item is drawn, and the game's own aim still matches. Menu text
   (the Controls screen's letters reach past MENU_RAMP_IN) is told apart by being drawn from the game's letter
   routine, and is never moved by the ramp. */
#define ADDR_FRAME_FN    0x4D9214u /* -> frame function */
#define FRAME_GAMEPLAY   0x4289E0u /* gameplay (0x412C70 = menu screens) */
#define ADDR_GAME_STATE  0x8BDA80u /* byte: 0x12 / 0x13 = the in-game menu is drawn over the game (0x0A = play) */
#define MENU_RAMP_IN     0.55      /* 4:3 screen x: the menu's text ends at 0.5 */
#define MENU_RAMP_OUT    0.70      /* 4:3 screen x: the HUD's side items start at 0.71 */
#define VP_CONTEXT       0x50u     /* viewport attributes -> context; context +0x2264 -> camera */
#define CTX_CAMERA       0x2264u
#define CAM_MATRIX       0x0Cu     /* camera: 0x58-byte world-to-camera matrix */
#define CAM_FOV_X        0x64u     /* horizontal field of view (radians) */
#define CAM_FOV_Y        0x68u     /* vertical field of view (radians) */
/* 0x58-byte matrix: +0 type flags, +4 translation, +0x34 3x3 (column-major) valid when type & 0x80.
   type & 0x70 == 0: identity (translation ignored). */
#define MAT_TYPE  0x00u
#define MAT_POS   0x04u
#define MAT_LIN   0x34u
#define CAM_CENTER_X 0x84u /* camera: screen x of the view's centre (pixels) */
#define CAM_CENTER_Y 0x88u /* camera: screen y of the view's centre (pixels, downwards; camera y is up) */

/* The dialogue box: a flat rectangle drawn by 0x446500(viewport attributes, left, right, top, bottom, material)
   at the text viewport's pixel edges, read from the game's copy of that viewport's attributes (ADDR_TEXT_VP: +0
   height, +4 width, +0x24/+0x28/+0x2C/+0x30 top/bottom/left/right in pixels). It spans 5-95 % of the screen.
   Just before the box, the game asks 0x445AE0(box material, &out) whether to draw it; right after, it passes
   the same edges to 0x43EFD0 for what follows. So the box is fitted to the text by changing the left/right/bottom
   edges after 0x445AE0 and putting them back at 0x43EFD0. The text is the glyphs the letter routine draws while
   one of the game's two dialogue routines runs: 0x418590 draws its text into the text viewport, 0x418D90 (word-
   wrapped text) into the full-screen one; both draw the box the same way. */
#define ADDR_TEXT_VP     0x8C03ACu
#define ADDR_DIALOG_A    0x418590u
static const uint8_t SIG_DIALOG_A[] = {0xA1, 0x34, 0xD6, 0x4E, 0x00, 0x83, 0xEC, 0x6C};
#define ADDR_DIALOG_B    0x418D90u
static const uint8_t SIG_DIALOG_B[] = {0xA1, 0x2C, 0x46, 0x8A, 0x00, 0x81, 0xEC, 0x84, 0x00, 0x00, 0x00};
#define ADDR_BOX_MAT     0x4ED63Cu /* -> the box's material */
#define ADDR_BOX_QUERY   0x445AE0u
static const uint8_t SIG_BOX_QUERY[] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x48, 0x48};
#define ADDR_BOX_EDGES   0x43EFD0u
static const uint8_t SIG_BOX_EDGES[] = {0x8B, 0x44, 0x24, 0x10, 0x8B, 0x4C, 0x24, 0x0C};
#define VP_HEIGHT 0x00u
#define VP_WIDTH  0x04u
#define VP_TOP    0x24u
#define VP_BOTTOM 0x28u
#define VP_LEFT   0x2Cu
#define VP_RIGHT  0x30u

static struct {
    double center_zone; /* objects whose 4:3 position is within this fraction of the half-width stay put */
    double inset;       /* moved objects stop this fraction of the screen width short of the full move */
    int fit_box;        /* narrow the dialogue box to its text */
    double box_pad;     /* space each side of the text, as a fraction of the box's height */
    int log;
} cfg;

/* Letters drawn by the dialogue routines since the box was last drawn (screen pixels). Not all of them are the
   dialogue: other text drawn while a dialogue routine runs (such as the Look mode camera icon) comes too. So the
   letters are grouped, each joining any other within JOIN_X of the box's width sideways and JOIN_Y of its height
   up or down (words of a line are under 50 px apart, lines 47 px, in a 1730 x 217 px box at 1080p), and the
   largest group is taken as the dialogue. */
#define MAX_GLYPHS 1024
#define JOIN_X     0.1
#define JOIN_Y     0.3
static float g_gx[MAX_GLYPHS], g_gy[MAX_GLYPHS];
static int g_text_n;

/* The text's lines (pixels), to find the line spacing: a letter's point is about its middle, so the descenders
   of p, y... reach about half a line below the last line's point. Letters of one line are not all at the same
   height (punctuation sits a few pixels lower), so heights closer than ROW_MERGE of the box's height count as
   one line (lines are 47 px apart, punctuation 4 px off). */
#define MAX_TEXT_ROWS 16
#define ROW_MERGE  0.1
#define LINE_GUESS 0.22 /* line spacing as a fraction of the game's box height, for one-line text (47 / 217 px) */

typedef struct {
    int n;                        /* letters in the dialogue's group */
    double lo, hi, top, bot;      /* their extent */
    double pitch;                 /* line spacing; 0 = one line */
} text_extent_t;

static void text_extent(int n, int32_t box_w, int32_t box_h, text_extent_t *e)
{
    static int16_t group[MAX_GLYPHS];
    static int16_t stack[MAX_GLYPHS];
    double jx = JOIN_X * box_w, jy = JOIN_Y * box_h;
    int ngroups = 0, best = -1, best_n = 0;
    for (int i = 0; i < n; i++)
        group[i] = -1;
    for (int i = 0; i < n; i++) {
        if (group[i] >= 0)
            continue;
        int g = ngroups++, sp = 0, cnt = 0;
        group[i] = (int16_t)g;
        stack[sp++] = (int16_t)i;
        while (sp) {
            int a = stack[--sp];
            cnt++;
            for (int b = 0; b < n; b++)
                if (group[b] < 0 && fabs(g_gx[a] - g_gx[b]) < jx && fabs(g_gy[a] - g_gy[b]) < jy) {
                    group[b] = (int16_t)g;
                    stack[sp++] = (int16_t)b;
                }
        }
        if (cnt > best_n)
            best_n = cnt, best = g;
    }
    e->n = best_n;
    e->pitch = 0;
    if (!best_n)
        return;
    double rows[MAX_TEXT_ROWS], merge = box_h > 40 ? ROW_MERGE * box_h : 4.0;
    int nrows = 0, first = 1;
    for (int i = 0; i < n; i++) {
        if (group[i] != best)
            continue;
        double x = g_gx[i], y = g_gy[i];
        if (first || x < e->lo)
            e->lo = x;
        if (first || x > e->hi)
            e->hi = x;
        if (first || y < e->top)
            e->top = y;
        if (first || y > e->bot)
            e->bot = y;
        first = 0;
        int r = 0;
        while (r < nrows && fabs(rows[r] - y) >= merge)
            r++;
        if (r == nrows && nrows < MAX_TEXT_ROWS)
            rows[nrows++] = y;
    }
    for (int i = 0; i < nrows; i++)
        for (int j = 0; j < nrows; j++) {
            double d = rows[j] - rows[i];
            if (d > merge && (e->pitch == 0 || d < e->pitch))
                e->pitch = d;
        }
}
static int g_box_narrowed;
static int32_t g_box_left, g_box_right, g_box_bottom, g_box_new_left, g_box_new_right, g_box_new_bottom;
static int g_box_logged;
static int g_in_dialog; /* inside one of the dialogue routines */

/* Screen x and y (pixels) of the object being sent to viewport attributes `attr`; 0 = can't tell. */
static int object_screen_xy(uintptr_t attr, double *px, double *py)
{
    int ok = 1;
    uintptr_t ctx = rd32(attr + VP_CONTEXT, &ok);
    uintptr_t cam = rd32(ctx + CTX_CAMERA, &ok);
    uintptr_t m = rd32(ADDR_CUR_MATRIX, &ok);
    if (!ok || !cam || !mem_ok(cam, 0x90, READ_FLAGS) || !mem_ok(m, 0x58, READ_FLAGS))
        return 0;
    uintptr_t cm = cam + CAM_MATRIX;
    if (!(*(volatile uint32_t *)(cm + MAT_TYPE) & 0x80) || !(*(volatile uint32_t *)(m + MAT_TYPE) & 0x70))
        return 0;
    float fx = rdf(cam + CAM_FOV_X);
    int32_t w = *(volatile int32_t *)(attr + VP_WIDTH);
    if (!(fx > 0.1f && fx < 3.1f) || w <= 0)
        return 0;
    const volatile float *t = (const volatile float *)(m + MAT_POS);
    const volatile float *L = (const volatile float *)(cm + MAT_LIN);
    const volatile float *T = (const volatile float *)(cm + MAT_POS);
    double x = T[0] + L[0] * t[0] + L[3] * t[1] + L[6] * t[2];
    double y = T[1] + L[1] * t[0] + L[4] * t[1] + L[7] * t[2];
    double z = T[2] + L[2] * t[0] + L[5] * t[1] + L[8] * t[2];
    if (!(z > 0.01))
        return 0;
    double scale = (w * 0.5) / tan(fx * 0.5); /* square pixels: the same scale both ways */
    *px = rdf(cam + CAM_CENTER_X) + x / z * scale;
    *py = rdf(cam + CAM_CENTER_Y) - y / z * scale;
    return 1;
}

static void box_restore(void)
{
    if (!g_box_narrowed)
        return;
    *(volatile int32_t *)(ADDR_TEXT_VP + VP_LEFT) = g_box_left;
    *(volatile int32_t *)(ADDR_TEXT_VP + VP_RIGHT) = g_box_right;
    *(volatile int32_t *)(ADDR_TEXT_VP + VP_BOTTOM) = g_box_bottom;
    g_box_narrowed = 0;
}

/* The game is about to draw the dialogue box (if *out comes back non-zero): fit its edges to the text. The top
   stays where the game puts it (the text hangs from it); the bottom comes up to leave the same space under the
   text as there is above it, never lower than the game's own bottom. Text reaching past the box (scrolled, or
   cut off at the bottom) keeps the game's height. Half a line is added under the last line for descenders. */
static void box_fit(uint32_t *out)
{
    if (g_box_narrowed)
        return; /* the box drawing itself asks again (0x446500 -> 0x445BC0): keep the narrowed edges */
    int n = g_text_n;
    g_text_n = 0;
    if (g_box_logged < 3 && (!n || !mem_ok((uintptr_t)out, 4, READ_FLAGS) || !*out)) {
        g_box_logged++;
        tlog("hud: dialogue box left as it is (%d glyphs seen, draw %d)", n,
             mem_ok((uintptr_t)out, 4, READ_FLAGS) ? (int)*out : -1);
    }
    if (!n || !mem_ok((uintptr_t)out, 4, READ_FLAGS) || !*out)
        return;
    volatile int32_t *vp = (volatile int32_t *)ADDR_TEXT_VP;
    int32_t left = vp[VP_LEFT / 4], right = vp[VP_RIGHT / 4];
    int32_t top = vp[VP_TOP / 4], bottom = vp[VP_BOTTOM / 4];
    int32_t h = bottom - top;
    text_extent_t e;
    text_extent(n, right - left, h, &e);
    double lo = e.lo, hi = e.hi, ty = e.top, by = e.bot, pitch = e.pitch;
    double pad = cfg.box_pad * (h > 0 ? h : 0);
    int32_t nl = (int32_t)floor(lo - pad), nr = (int32_t)ceil(hi + pad);
    if (nl < left)
        nl = left;
    if (nr > right)
        nr = right;
    if (nr - nl < 8)
        nl = left, nr = right;
    int32_t nb = bottom;
    if (ty >= top && by <= bottom) {
        if (pitch <= 0)
            pitch = LINE_GUESS * h;
        nb = (int32_t)ceil(by + 0.5 * pitch + (ty - top));
        if (nb > bottom)
            nb = bottom;
        if (nb - top < 8)
            nb = bottom;
    }
    if (nl == left && nr == right && nb == bottom)
        return;
    g_box_left = left;
    g_box_right = right;
    g_box_bottom = bottom;
    g_box_new_left = nl;
    g_box_new_right = nr;
    g_box_new_bottom = nb;
    vp[VP_LEFT / 4] = nl;
    vp[VP_RIGHT / 4] = nr;
    vp[VP_BOTTOM / 4] = nb;
    g_box_narrowed = 1;
    if (g_box_logged < 3) { /* the first few per load, to confirm it works */
        g_box_logged++;
        tlog("hud: dialogue box x %d..%d -> %d..%d, y %d..%d -> %d..%d (text x %.0f..%.0f y %.0f..%.0f, %d of %d glyphs)",
             left, right, nl, nr, top, bottom, top, nb, lo, hi, ty, by, e.n, n);
        tlog("hud: dialogue text line spacing %.0f px", pitch);
    }
}

/* rows of HUD objects (same depth, same screen height); a pause of FRAME_GAP_MS between objects = new frame */
#define MAX_ROWS     96
#define MAX_OBJS     1024
#define MAX_ROW_OBJS 128
#define FRAME_GAP_MS 4.0
#define ROW_DY       0.05 /* screen units (-1..1) */
#define CLUSTER_GAP  0.2  /* 4:3 screen units: letters of a line are about 0.05 apart, HUD and menu text 0.28+ */
typedef struct {
    double z, y;
} row_t;
typedef struct {
    int row;
    uint32_t obj;
    double x;
} obj_t;
static row_t g_rows[2][MAX_ROWS];
static obj_t g_objs[2][MAX_OBJS];
static int g_nrows[2], g_nobjs[2], g_cur; /* [g_cur] = this frame, the other = the frame before */
static LARGE_INTEGER g_last_draw, g_qpf;

static int find_row(int frame, double z, double y)
{
    for (int i = 0; i < g_nrows[frame]; i++)
        if (fabs(g_rows[frame][i].z - z) < 0.01 && fabs(g_rows[frame][i].y - y) < ROW_DY)
            return i;
    return -1;
}

static int drawn_in(int frame, uint32_t obj)
{
    for (int i = 0; i < g_nobjs[frame]; i++)
        if (g_objs[frame][i].obj == obj)
            return 1;
    return 0;
}

static int cmp_double(const void *a, const void *b)
{
    double d = *(const double *)a - *(const double *)b;
    return (d > 0) - (d < 0);
}

/* Does the cluster around x in row `row` of frame `frame` reach into the middle? -1 = x not seen there. */
static int cluster_in_middle(int frame, int row, double x)
{
    double xs[MAX_ROW_OBJS];
    int n = 0;
    for (int i = 0; i < g_nobjs[frame] && n < MAX_ROW_OBJS; i++)
        if (g_objs[frame][i].row == row)
            xs[n++] = g_objs[frame][i].x;
    qsort(xs, (size_t)n, sizeof xs[0], cmp_double);
    int k = -1;
    for (int i = 0; i < n; i++)
        if (fabs(xs[i] - x) < 0.01) {
            k = i;
            break;
        }
    if (k < 0)
        return -1;
    int lo = k, hi = k;
    while (lo > 0 && xs[lo] - xs[lo - 1] < CLUSTER_GAP)
        lo--;
    while (hi < n - 1 && xs[hi + 1] - xs[hi] < CLUSTER_GAP)
        hi++;
    return xs[lo] <= cfg.center_zone && xs[hi] >= -cfg.center_zone;
}

/* objects moved in play (no in-game menu), remembered so they keep moving while the Esc menu is up. Kept in the
   module's slice of the loader's state block, so a hot reload doesn't forget them. */
#define MAX_KNOWN   64
#define STATE_MAGIC 0x48554431u /* change when the meaning of a field changes */
typedef struct {
    uint32_t obj;
    float x, y, z;
} known_t;
struct hud_state {
    uint32_t magic, size;
    int32_t nknown, next;
    known_t known[MAX_KNOWN];
};
static struct hud_state g_fallback, *S = &g_fallback;
#define g_known      (S->known)
#define g_nknown     (S->nknown)
#define g_known_next (S->next)

static int is_known(uint32_t obj, double x, double y, double z)
{
    for (int i = 0; i < g_nknown; i++)
        if (g_known[i].obj == obj && fabs(g_known[i].x - x) < 0.005 && fabs(g_known[i].y - y) < 0.005 &&
            fabs(g_known[i].z - z) < 0.01)
            return 1;
    return 0;
}

static void remember(uint32_t obj, double x, double y, double z)
{
    if (is_known(obj, x, y, z))
        return;
    g_known[g_known_next] = (known_t){obj, (float)x, (float)y, (float)z};
    g_known_next = (g_known_next + 1) % MAX_KNOWN;
    if (g_nknown < MAX_KNOWN)
        g_nknown++;
}

static unsigned g_frames; /* HUD frames since loading */
static int g_in_text;     /* inside the game's letter routine: the object being sent is a text glyph */
static int g_menu_seen, g_menu_text; /* one-off check that menu text is recognised */
static int g_logged;

static uintptr_t hud_camera(void)
{
    int ok = 1;
    uint16_t dev = *(volatile uint16_t *)ADDR_DEVICE_ID;
    uint16_t vp = *(volatile uint16_t *)ADDR_HUD_VP_ID;
    if (dev > 8 || vp > 16)
        return 0;
    uintptr_t d = rd32(ADDR_DEVICES + 4u * dev, &ok);
    uintptr_t attr = rd32(d + 0x6C + 4u * vp, &ok);
    uintptr_t ctx = rd32(attr + VP_CONTEXT, &ok);
    uintptr_t cam = rd32(ctx + CTX_CAMERA, &ok);
    return ok ? cam : 0;
}

static int hud_hook(uint32_t addr, uint32_t *args, game_fn_t orig, uint32_t *ret)
{
    if (addr == ADDR_TEXT_LETTER) {
        g_in_text++;
        *ret = orig(args[0], args[1], args[2], args[3]);
        g_in_text--;
        return 1;
    }
    if (addr == ADDR_DIALOG_A || addr == ADDR_DIALOG_B) {
        g_in_dialog++;
        *ret = orig(args[0], args[1], args[2], args[3]);
        g_in_dialog--;
        return 1;
    }
    if (addr == ADDR_BOX_QUERY) {
        int okm = 1;
        if (!cfg.fit_box || args[0] != rd32(ADDR_BOX_MAT, &okm) || !okm)
            return 0;
        *ret = orig(args[0], args[1], args[2], args[3]);
        box_fit((uint32_t *)args[1]);
        return 1;
    }
    if (addr == ADDR_BOX_EDGES) {
        if (g_box_narrowed && (int32_t)args[0] == g_box_new_left && (int32_t)args[1] == g_box_new_right &&
            (int32_t)args[3] == g_box_new_bottom) {
            args[0] = (uint32_t)g_box_left;
            args[1] = (uint32_t)g_box_right;
            args[3] = (uint32_t)g_box_bottom;
        }
        box_restore();
        return 0;
    }
    if (addr != ADDR_SEND_OBJECT)
        return 0;
    /* a glyph drawn by a dialogue routine. HUD items drawn as text while one runs (the Look mode camera icon)
       are taken back out below, where this module moves them out to the side or holds them for a frame. */
    int glyph = -1;
    if (cfg.fit_box && g_in_dialog > 0 && g_in_text > 0) {
        double px, py;
        if (g_text_n < MAX_GLYPHS && object_screen_xy(args[0], &px, &py)) {
            g_gx[g_text_n] = (float)px;
            g_gy[g_text_n] = (float)py;
            glyph = g_text_n++;
        }
    }
    int ok = 1;
    if (rd32(ADDR_FRAME_FN, &ok) != FRAME_GAMEPLAY || !ok)
        return 0;
    uintptr_t ctx = rd32((uintptr_t)args[0] + VP_CONTEXT, &ok);
    uintptr_t cam = rd32(ctx + CTX_CAMERA, &ok);
    if (!ok || !cam || cam != hud_camera() || !mem_ok(cam, 0x70, READ_FLAGS))
        return 0;
    uintptr_t m = rd32(ADDR_CUR_MATRIX, &ok);
    if (!ok || !mem_ok(m, 0x58, WRITE_FLAGS))
        return 0;
    uintptr_t cm = cam + CAM_MATRIX;
    uint32_t ctype = *(volatile uint32_t *)(cm + MAT_TYPE);
    uint32_t mtype = *(volatile uint32_t *)(m + MAT_TYPE);
    if (!(ctype & 0x80) || !(mtype & 0x70))
        return 0;

    float fx = rdf(cam + CAM_FOV_X), fy = rdf(cam + CAM_FOV_Y);
    if (!(fx > 0.1f && fx < 3.1f && fy > 0.1f && fy < 3.1f))
        return 0;
    double tan_now = tan(fx * 0.5), tan_43 = tan(fy * 0.5) * (4.0 / 3.0);

    /* object origin in camera space: camera translation + camera 3x3 * object translation */
    volatile float *t = (volatile float *)(m + MAT_POS);
    const volatile float *L = (const volatile float *)(cm + MAT_LIN);
    const volatile float *T = (const volatile float *)(cm + MAT_POS);
    double p[3];
    for (int r = 0; r < 3; r++)
        p[r] = T[r] + L[r] * t[0] + L[3 + r] * t[1] + L[6 + r] * t[2];
    if (!(p[2] > 0.01))
        return 0;
    double ndc43 = p[0] / (p[2] * tan_43);
    double ndcy = p[1] / (p[2] * tan(fy * 0.5));

    /* frame and row bookkeeping */
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_qpf.QuadPart)
        QueryPerformanceFrequency(&g_qpf);
    if ((double)(now.QuadPart - g_last_draw.QuadPart) * 1000.0 / (double)g_qpf.QuadPart > FRAME_GAP_MS) {
        g_cur ^= 1;
        g_nrows[g_cur] = g_nobjs[g_cur] = 0;
        g_frames++;
    }
    g_last_draw = now;
    int row = find_row(g_cur, p[2], ndcy);
    if (row < 0 && g_nrows[g_cur] < MAX_ROWS) {
        row = g_nrows[g_cur]++;
        g_rows[g_cur][row].z = p[2];
        g_rows[g_cur][row].y = ndcy;
    }
    if (row >= 0 && g_nobjs[g_cur] < MAX_OBJS) {
        g_objs[g_cur][g_nobjs[g_cur]].row = row;
        g_objs[g_cur][g_nobjs[g_cur]].obj = args[1];
        g_objs[g_cur][g_nobjs[g_cur]++].x = ndc43;
    }
    int prow = find_row(g_cur ^ 1, p[2], ndcy);
    int in_middle = prow < 0 ? -1 : cluster_in_middle(g_cur ^ 1, prow, ndc43);
    int side = in_middle != 0 ? 0 : ndc43 < 0 ? -1 : 1;
    uint8_t state = *(volatile uint8_t *)ADDR_GAME_STATE;
    int in_menu = state == 0x12 || state == 0x13;
    int known = in_menu && is_known(args[1], ndc43, ndcy, p[2]);
    if (in_menu) {
        side = ndc43 < 0 ? -1 : 1; /* the HUD as in play; anything else by the ramp below */
    } else if (side) {
        remember(args[1], ndc43, ndcy, p[2]);
    }

    /* new on screen and outside the middle: wait a frame to know its cluster rather than flash at the 4:3 spot
       (no caller of the draw function uses its result) */
    if (!in_menu && in_middle < 0 && fabs(ndc43) > cfg.center_zone && g_frames > 1 && !drawn_in(g_cur ^ 1, args[1])) {
        if (glyph >= 0 && glyph == g_text_n - 1)
            g_text_n--;
        *ret = 0;
        return 1;
    }

    if (in_menu && g_menu_seen < 400) {
        g_menu_text += g_in_text > 0;
        if (++g_menu_seen == 400)
            tlog("hud: in-game menu, %d of 400 objects drawn as text", g_menu_text);
    }

    double ramp = 1.0;
    if (in_menu && !known && g_in_text > 0) {
        ramp = 0; /* menu text stays where the game put it */
    } else if (in_menu && !known) {
        ramp = (fabs(ndc43) - MENU_RAMP_IN) / (MENU_RAMP_OUT - MENU_RAMP_IN);
        ramp = ramp < 0 ? 0 : ramp > 1 ? 1 : ramp;
    }
    double dx = 0;
    if (side && ramp > 0) {
        /* the full move keeps the 4:3 distance from the edge; the inset (2 * width fraction in screen units)
           brings it back in, but never further in than the game's own 4:3 place */
        double move = p[2] * (tan_now - tan_43) - 2.0 * cfg.inset * p[2] * tan_now;
        if (move > 0)
            dx = side * move * ramp;
    }

    if (cfg.log && g_frames == 60 && g_logged < 150) { /* one whole frame, a moment after loading */
        g_logged++;
        tlog("hud: obj %08X cam (%.3f %.3f %.3f) 4:3 x %.3f y %.3f, cluster in middle %d -> shift %.3f",
             args[1], p[0], p[1], p[2], ndc43, ndcy, in_middle, dx);
        QueryPerformanceCounter(&g_last_draw); /* writing the log is slow: don't count it as a frame gap */
    }
    /* LogObjects=2: while the Esc menu is up, log the menu's own objects out at the sides (its cursor) */
    static DWORD s_last_menu_log;
    if (cfg.log == 2 && in_menu && !known && fabs(ndc43) > 0.5 && g_logged < 400 &&
        GetTickCount() - s_last_menu_log > 50u) {
        s_last_menu_log = GetTickCount();
        g_logged++;
        tlog("hud: menu obj %08X 4:3 x %.3f y %.3f z %.2f, cluster in middle %d -> shift %.3f", args[1], ndc43, ndcy,
             p[2], in_middle, dx);
        QueryPerformanceCounter(&g_last_draw);
    }
    if (dx == 0)
        return 0;
    if (glyph >= 0 && glyph == g_text_n - 1)
        g_text_n--; /* a HUD item, not the dialogue */

    /* world-space delta that moves the object by dx along the camera's x: rows of the 3x3 (inverse rotation) */
    double n = (double)L[0] * L[0] + (double)L[3] * L[3] + (double)L[6] * L[6];
    if (!(n > 1e-6))
        return 0;
    float save[3] = {t[0], t[1], t[2]};
    t[0] = (float)(save[0] + L[0] * dx / n);
    t[1] = (float)(save[1] + L[3] * dx / n);
    t[2] = (float)(save[2] + L[6] * dx / n);
    *ret = orig(args[0], args[1], args[2], args[3]);
    t[0] = save[0];
    t[1] = save[1];
    t[2] = save[2];
    return 1;
}

static int hud_init(void *state)
{
    S = state ? (struct hud_state *)state : &g_fallback;
    if (S->magic != STATE_MAGIC || S->size != sizeof *S || S->nknown < 0 || S->nknown > MAX_KNOWN ||
        S->next < 0 || S->next >= MAX_KNOWN) {
        memset(S, 0, sizeof *S);
        S->magic = STATE_MAGIC;
        S->size = sizeof *S;
    }
    cfg.center_zone = ini_double(SECTION, "CenterZone", 0.35);
    cfg.inset = ini_double(SECTION, "EdgeInset", 2.0) / 100.0;
    if (cfg.inset < 0)
        cfg.inset = 0;
    cfg.log = ini_int(SECTION, "LogObjects", 0);
    cfg.fit_box = ini_int(SECTION, "FitDialogueBox", 1);
    cfg.box_pad = ini_double(SECTION, "DialogueBoxPadding", 25.0) / 100.0;
    if (cfg.box_pad < 0)
        cfg.box_pad = 0;
    g_text_n = 0;
    g_box_narrowed = 0;
    g_box_logged = 0;
    g_in_dialog = 0;
    g_logged = 0;
    g_frames = 0;
    g_in_text = 0;
    g_menu_seen = g_menu_text = 0;
    g_nrows[0] = g_nrows[1] = g_nobjs[0] = g_nobjs[1] = 0;
    if (!game_hook(ADDR_SEND_OBJECT, SIG_SEND_OBJECT, sizeof SIG_SEND_OBJECT, 7)) {
        tlog("hud: the game's object drawing code is not as expected; HUD left as it is");
        return 0;
    }
    if (!game_hook(ADDR_TEXT_LETTER, SIG_TEXT_LETTER, sizeof SIG_TEXT_LETTER, 6))
        tlog("hud: the game's letter drawing code is not as expected; menu text past the middle may move");
    if (cfg.fit_box && !(game_hook(ADDR_BOX_QUERY, SIG_BOX_QUERY, sizeof SIG_BOX_QUERY, 7) &&
                         game_hook(ADDR_BOX_EDGES, SIG_BOX_EDGES, sizeof SIG_BOX_EDGES, 8) &&
                         game_hook(ADDR_DIALOG_A, SIG_DIALOG_A, sizeof SIG_DIALOG_A, 5) &&
                         game_hook(ADDR_DIALOG_B, SIG_DIALOG_B, sizeof SIG_DIALOG_B, 5))) {
        tlog("hud: the game's dialogue box code is not as expected; box left full width");
        cfg.fit_box = 0;
    }
    tlog("hud: CenterZone %.2f, EdgeInset %.1f%%, FitDialogueBox %d, DialogueBoxPadding %.0f%%, LogObjects %d",
         cfg.center_zone, cfg.inset * 100.0, cfg.fit_box, cfg.box_pad * 100.0, cfg.log);
    return 1;
}

const qol_module hud_module = {
    "HUD", sizeof(struct hud_state), hud_init, NULL, NULL, NULL, hud_hook,
};
