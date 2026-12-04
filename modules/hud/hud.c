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
 * and not in reading order (all of one letter, then the next). So objects are grouped into rows: the same depth
 * and the same height on screen. An object moves only if it is outside the middle (CenterZone) and its row had
 * nothing in the middle in the previous frame. A line of text always has letters in the middle, so it stays
 * whole; HUD elements sit in the corners. A row seen for the first time stays put for that one frame.
 *
 * Runs inside TTQoL.dll (core/core.c). Settings: [HUD] in TTQoL.ini. Contains no game code.
 * Research: docs/research/06-hud-research.md.
 */
#include "module.h"

#define SECTION "HUD"

/* (viewport attributes, object, flags, ...): sends one object to a viewport with the current matrix. */
#define ADDR_SEND_OBJECT 0x4460C0u
static const uint8_t SIG_SEND_OBJECT[] = {0x8B, 0x44, 0x24, 0x08, 0x83, 0xEC, 0x08, 0x66, 0x81, 0x38, 0xC4, 0x09};

#define ADDR_CUR_MATRIX  0x93E2A4u /* -> current object matrix (world), top of the game's matrix stack */
#define ADDR_DEVICES     0x93E2C0u /* -> device structs by index; device +0x6C + 4*viewport -> viewport attributes */
#define ADDR_DEVICE_ID   0x8BE064u /* word: the game's display device */
#define ADDR_HUD_VP_ID   0x8BE0CCu /* word: the HUD viewport */
/* What the engine runs each frame: the menu screens (title, options...) draw their 3D letters through the same
   viewport, so the HUD is only moved while the game itself runs and no in-game menu is up. */
#define ADDR_FRAME_FN    0x4D9214u /* -> frame function */
#define FRAME_GAMEPLAY   0x4289E0u /* gameplay (0x412C70 = menu screens) */
#define ADDR_GAME_STATE  0x8BDA80u /* byte: 0x12 / 0x13 = an in-game menu is drawn over the game */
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

static struct {
    double center_zone; /* objects whose 4:3 position is within this fraction of the half-width stay put */
    double inset;       /* moved objects stop this fraction of the screen width short of the full move */
    int log;
} cfg;

/* rows of HUD objects (same depth, same screen height); a pause of FRAME_GAP_MS between objects = new frame */
#define MAX_ROWS     96
#define FRAME_GAP_MS 4.0
#define ROW_DY       0.05 /* screen units (-1..1) */
typedef struct {
    double z, y;
    int middle; /* something in it lies in the middle */
} row_t;
static row_t g_rows[2][MAX_ROWS];
static int g_nrows[2], g_cur; /* g_rows[g_cur] = this frame, the other = the frame before */
static LARGE_INTEGER g_last_draw, g_qpf;

static row_t *find_row(int frame, double z, double y)
{
    for (int i = 0; i < g_nrows[frame]; i++)
        if (fabs(g_rows[frame][i].z - z) < 0.01 && fabs(g_rows[frame][i].y - y) < ROW_DY)
            return &g_rows[frame][i];
    return NULL;
}

static unsigned g_frames; /* HUD frames since loading */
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
    if (addr != ADDR_SEND_OBJECT)
        return 0;
    int ok = 1;
    if (rd32(ADDR_FRAME_FN, &ok) != FRAME_GAMEPLAY || !ok)
        return 0;
    uint8_t state = *(volatile uint8_t *)ADDR_GAME_STATE;
    if (state == 0x12 || state == 0x13)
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
        g_nrows[g_cur] = 0;
        g_frames++;
    }
    g_last_draw = now;
    int middle = fabs(ndc43) <= cfg.center_zone;
    row_t *row = find_row(g_cur, p[2], ndcy);
    if (!row && g_nrows[g_cur] < MAX_ROWS) {
        row = &g_rows[g_cur][g_nrows[g_cur]++];
        row->z = p[2];
        row->y = ndcy;
        row->middle = 0;
    }
    if (row && middle)
        row->middle = 1;
    const row_t *prev = find_row(g_cur ^ 1, p[2], ndcy);
    int side = (middle || !prev || prev->middle || (row && row->middle)) ? 0 : ndc43 < 0 ? -1 : 1;

    double dx = 0;
    if (side) {
        /* the full move keeps the 4:3 distance from the edge; the inset (2 * width fraction in screen units)
           brings it back in, but never further in than the game's own 4:3 place */
        double move = p[2] * (tan_now - tan_43) - 2.0 * cfg.inset * p[2] * tan_now;
        if (move > 0)
            dx = side * move;
    }

    if (cfg.log && g_frames == 60 && g_logged < 150) { /* one whole frame, a moment after loading */
        g_logged++;
        tlog("hud: obj %08X cam (%.3f %.3f %.3f) 4:3 x %.3f y %.3f, row seen %d, middle %d -> shift %.3f",
             args[1], p[0], p[1], p[2], ndc43, ndcy, prev != NULL, prev ? prev->middle : -1, dx);
        QueryPerformanceCounter(&g_last_draw); /* writing the log is slow: don't count it as a frame gap */
    }
    if (dx == 0)
        return 0;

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
    (void)state;
    cfg.center_zone = ini_double(SECTION, "CenterZone", 0.35);
    cfg.inset = ini_double(SECTION, "EdgeInset", 2.0) / 100.0;
    if (cfg.inset < 0)
        cfg.inset = 0;
    cfg.log = ini_int(SECTION, "LogObjects", 0);
    g_logged = 0;
    g_frames = 0;
    g_nrows[0] = g_nrows[1] = 0;
    if (!game_hook(ADDR_SEND_OBJECT, SIG_SEND_OBJECT, sizeof SIG_SEND_OBJECT, 7)) {
        tlog("hud: the game's object drawing code is not as expected; HUD left as it is");
        return 0;
    }
    tlog("hud: CenterZone %.2f, EdgeInset %.1f%%, LogObjects %d", cfg.center_zone, cfg.inset * 100.0, cfg.log);
    return 1;
}

const qol_module hud_module = {
    "HUD", 0, hud_init, NULL, NULL, NULL, hud_hook,
};
