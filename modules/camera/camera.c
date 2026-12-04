/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Camera module of the Tonic Trouble QoL mod: mouse turn and tilt, and the direct camera (the mod builds
 * the gameplay view itself: spring-follow on Ed, fixed distance, stops at walls through the game's own
 * collision sweep), while keeping the game's camera pointed the same way so Ed's controls follow the view.
 *
 * Runs inside TTQoL.dll (core/core.c). Settings: [Camera] in TTQoL.ini. Everything that must survive a
 * hot reload lives in struct camera_state, this module's slice of the loader's state block.
 * Contains no game code. See docs/research/02-camera-memory-map.md.
 */
#include "module.h"

#define SECTION "Camera" /* TTQoL.ini section */

/* ------------------------------------------------------------------ */
/* configuration (re-read on every reload)                              */
/* ------------------------------------------------------------------ */

static struct {
    double sens_deg;      /* camera turn in degrees per mouse count */
    int invert_x;         /* flip left/right */
    int toggle_vk;        /* virtual-key code that switches the mouse camera on/off */
    double behind_deg;    /* world angle of "behind Ed" relative to his facing (measured: 98.6) */
    double lead_s;        /* how far ahead to aim while turning, in seconds of turn rate */
    int block_game_mouse; /* hide mouse movement from the game */
    double tilt_sens_deg; /* camera tilt in degrees per mouse count; 0 = no tilt */
    int invert_y;         /* flip up/down */
    double pitch_min_deg; /* lowest camera elevation above the aim point (degrees) */
    double pitch_max_deg; /* highest camera elevation above the aim point (degrees) */
    int instant_turn;     /* draw the view at the mouse angle at once, ahead of the game's camera glide */
    double return_delay_s; /* hold the mouse angle this long before the game may swing back behind Ed */
    /* Direct camera: the drawn view is built by the mod (pivot on Ed with a light spring, yaw and pitch
       straight from the mouse, fixed distance), instead of being the game's lagging camera turned. */
    int direct_camera;
    double cam_distance;    /* distance from the aim point (game's own at rest: about 6.7) */
    double base_pitch_deg;  /* elevation with no tilt (game's own: about 26) */
    double follow_xy_s;     /* smoothing time of the pivot following Ed sideways/forwards (0 = locked) */
    double follow_z_s;      /* smoothing time of the pivot following Ed up/down (jumps, stairs) */
    double dist_return_s;   /* after a wall pulled the camera in, time to ease back out */
    double dist_hold_s;     /* after a wall pulled the camera in, wait this long before easing back out */
    double follow_max_lag;  /* the pivot never trails Ed by more than this (units; lifts, platforms) */
    double glide_max_dps;   /* top speed of turns the mod doesn't take from the mouse (degrees/s) */
    int game_collision;     /* pull in when the game's own camera is held close by a wall */
    int cam_angle_vk;       /* the game's Camera Angle key (user's: Num4), to tell its jumps from the swing-back */
    double coll_max_angle_deg; /* game-camera wall check: only when it is this close to our line of sight */
    double approach_speed;  /* Ed moving towards the camera faster than this (units/s): ignore wall checks */
    int sync_local_matrix;  /* also write it into the camera's own (local) matrix, [cam+0x20] */
    int sync_cam_position;  /* also write the position (0 = direction only; the game keeps its own position) */
    int trace_cam_writes;   /* research aid: log which game code writes the camera position (3 s) */
    int camera_collision;   /* sweep the game's camera collision sphere along our line of sight */
    /* Climb: a wall close behind Ed would pull the camera into him; instead raise (or lower) the view to the
       nearest height angle whose line of sight is open */
    int sweep_ed_sector;     /* also sweep against the walls of Ed's sector (the game camera's own can be far away) */
    int ed_collision;        /* also sweep Ed's own collision sphere along the line (walls the camera ignores) */
    double ed_sphere_height; /* height of Ed's collision sphere above his matrix (measured 1.3) */
    int diag_vk;             /* research aid: key that logs a collision diagnosis of the current view (0 = off) */
    int climb;
    double climb_block;      /* the line counts as blocked when it is open for less than this (units) */
    double climb_step_deg;   /* height angle step of the search */
    double climb_min_deg, climb_max_deg; /* height angle limits of the search (also within PitchMin/MaxDeg) */
    double climb_in_s, climb_out_s;      /* easing time into a climb and back out of it */
    int sync_game_camera;   /* write the drawn camera pose back into the game's camera object, so Ed's
                               controls (and its wall checks) work from the camera you see */
    /* Look mode (first person): the mouse turns Ed (the game's view follows him) and tilts the view */
    int mouse_look;
    double look_sens_deg;     /* degrees per mouse count, both axes */
    double look_pitch_min_deg, look_pitch_max_deg; /* view pitch limits (negative = down) */
    int look_sets_camera;     /* after Look, put the third-person camera behind the direction you looked */
    int look_keys;            /* 1 = the game's keys keep turning and tilting the Look view too */
    int cine_pause;           /* pause the mouse camera while the game's camera is in a scripted state (cutscenes) */
} cfg;

static void load_config(void)
{
    cfg.sens_deg = ini_double(SECTION, "Sensitivity", 0.15);
    cfg.invert_x = ini_int(SECTION, "InvertX", 0);
    cfg.toggle_vk = ini_int(SECTION, "ToggleKey", VK_F8);
    cfg.behind_deg = ini_double(SECTION, "BehindAngleDeg", 98.6);
    cfg.lead_s = ini_double(SECTION, "LeadSeconds", 0.25);
    cfg.block_game_mouse = ini_int(SECTION, "BlockGameMouse", 0);
    cfg.tilt_sens_deg = ini_double(SECTION, "TiltSensitivity", 0.15);
    cfg.invert_y = ini_int(SECTION, "InvertY", 0);
    cfg.pitch_min_deg = ini_double(SECTION, "PitchMinDeg", -40.0);
    cfg.pitch_max_deg = ini_double(SECTION, "PitchMaxDeg", 70.0);
    cfg.instant_turn = ini_int(SECTION, "InstantTurn", 1);
    cfg.return_delay_s = ini_double(SECTION, "ReturnDelaySeconds", 4.0);
    cfg.direct_camera = ini_int(SECTION, "DirectCamera", 1);
    cfg.cam_distance = ini_double(SECTION, "CameraDistance", 7.0);
    cfg.coll_max_angle_deg = ini_double(SECTION, "CollisionMaxAngleDeg", 30.0);
    cfg.approach_speed = ini_double(SECTION, "ApproachSpeed", 1.5);
    cfg.base_pitch_deg = ini_double(SECTION, "DefaultPitchDeg", 26.0);
    cfg.follow_xy_s = ini_double(SECTION, "FollowSmoothing", 0.08);
    cfg.follow_z_s = ini_double(SECTION, "FollowSmoothingVertical", 0.20);
    cfg.dist_return_s = ini_double(SECTION, "DistanceReturnSeconds", 0.50);
    cfg.dist_hold_s = ini_double(SECTION, "DistanceHoldSeconds", 0.40);
    cfg.follow_max_lag = ini_double(SECTION, "FollowMaxLag", 0.5);
    cfg.glide_max_dps = ini_double(SECTION, "GlideMaxDegPerSec", 120.0);
    cfg.game_collision = ini_int(SECTION, "GameCollision", 1);
    cfg.cam_angle_vk = ini_int(SECTION, "CameraAngleKey", VK_NUMPAD4);
    cfg.sync_game_camera = ini_int(SECTION, "SyncGameCamera", 1);
    cfg.sync_local_matrix = ini_int(SECTION, "SyncLocalMatrix", 1);
    cfg.sync_cam_position = ini_int(SECTION, "SyncCameraPosition", 0);
    cfg.trace_cam_writes = ini_int(SECTION, "TraceCameraWrites", 0);
    cfg.camera_collision = ini_int(SECTION, "CameraCollision", 1);
    cfg.sweep_ed_sector = ini_int(SECTION, "SweepEdSector", 1);
    cfg.ed_collision = ini_int(SECTION, "EdCollision", 1);
    cfg.ed_sphere_height = ini_double(SECTION, "EdSphereHeight", 1.3);
    cfg.diag_vk = ini_int(SECTION, "CollisionDiagnoseKey", 0);
    cfg.climb = ini_int(SECTION, "Climb", 1);
    cfg.climb_block = ini_double(SECTION, "ClimbBlockDistance", 1.6);
    cfg.climb_step_deg = ini_double(SECTION, "ClimbStepDeg", 11.5);
    cfg.climb_min_deg = ini_double(SECTION, "ClimbMinDeg", -20.0);
    cfg.climb_max_deg = ini_double(SECTION, "ClimbMaxDeg", 77.0);
    cfg.climb_in_s = ini_double(SECTION, "ClimbInSeconds", 0.25);
    cfg.climb_out_s = ini_double(SECTION, "ClimbOutSeconds", 0.8);
    if (cfg.climb_step_deg < 1.0)
        cfg.climb_step_deg = 1.0;
    if (cfg.climb_max_deg > 89.0)
        cfg.climb_max_deg = 89.0;
    if (cfg.climb_min_deg < -89.0)
        cfg.climb_min_deg = -89.0;
    cfg.mouse_look = ini_int(SECTION, "MouseLook", 1);
    cfg.look_sens_deg = ini_double(SECTION, "LookSensitivity", cfg.sens_deg);
    cfg.look_pitch_min_deg = ini_double(SECTION, "LookPitchMinDeg", -80.0);
    cfg.look_pitch_max_deg = ini_double(SECTION, "LookPitchMaxDeg", 80.0);
    cfg.look_sets_camera = ini_int(SECTION, "LookSetsCamera", 1);
    cfg.look_keys = ini_int(SECTION, "LookKeys", 0);
    cfg.cine_pause = ini_int(SECTION, "PauseInCutscenes", 1);
    if (cfg.look_pitch_min_deg < -89.0)
        cfg.look_pitch_min_deg = -89.0;
    if (cfg.look_pitch_max_deg > 89.0)
        cfg.look_pitch_max_deg = 89.0;
    if (cfg.look_pitch_max_deg < cfg.look_pitch_min_deg)
        cfg.look_pitch_max_deg = cfg.look_pitch_min_deg;
    if (cfg.cam_distance < 1.0)
        cfg.cam_distance = 1.0;
    if (cfg.dist_return_s < 0.01)
        cfg.dist_return_s = 0.01;
    if (cfg.pitch_max_deg < cfg.pitch_min_deg)
        cfg.pitch_max_deg = cfg.pitch_min_deg;
}

/* ------------------------------------------------------------------ */
/* state (in the loader's block, so it survives a reload)               */
/* ------------------------------------------------------------------ */

#define STATE_MAGIC 0x54544D35u /* change when the meaning of a field changes */

struct camera_state {
    uint32_t magic, size;
    double world;          /* world-space camera angle around Ed that the mouse controls (radians) */
    double omega;          /* smoothed mouse turn rate (radians/s), used for lead */
    int active;            /* mouse has taken over the camera in this level */
    int have_written;
    uintptr_t last_cam;    /* camera object seen last frame */
    float last_written;    /* value we wrote last frame */
    int enabled_rt;        /* runtime on/off (toggle key) */
    int prev_toggle;
    LARGE_INTEGER qpf, prev_qpc;
    DWORD stat_t0;
    unsigned polls, writes, fails, look_frames;
    long sum_dx, sum_dy;
    /* Tilt (render-only): the drawn view is orbited up/down around the point the camera aims at. */
    double tilt;           /* elevation offset added to the game's camera (radians) */
    double tilt_e0;        /* game's own elevation, last frame */
    unsigned tilt_frames, tilt_skips;
    /* Instant turn: the drawn view is turned from the game camera's actual angle to world.
       Off (0) after the Camera Angle key moved the camera, until the game camera has caught up,
       so that key keeps its glide instead of snapping. */
    int yaw_sync;
    double yaw_max;        /* largest instant-turn correction this log period (radians) */
    DWORD last_dx_tick;    /* GetTickCount of the last mouse X movement */
    double stuck_s;        /* how long the game camera has failed to close a big gap, mouse idle */
    double prev_gap;       /* |correction| last frame (radians) */
    LARGE_INTEGER prev_view_qpc;
    /* the game changing the target angle while the mouse is still (stats per log period) */
    unsigned held, followed_small, followed_big;
    double max_small_step;
    /* direct camera */
    double view_yaw;       /* drawn yaw: mouse steps at once, other changes (Camera Angle key) glide */
    double piv[3], piv_vel[3];
    int have_piv;
    double dist_cur;
    LARGE_INTEGER render_qpc;
    unsigned direct_frames, coll_frames;
    DWORD cam_key_tick;    /* GetTickCount when the Camera Angle key was last seen held */
    unsigned sync_frames, early_syncs;
    /* mouse look (Look mode) */
    int in_look;           /* Look mode was on at the last mouse read */
    int look_seen;         /* the game's first-person camera has been seen this Look */
    double look_dp;        /* mouse pitch added to the game's own Look pitch (radians, + = up) */
    double look_game_pitch; /* the game's own Look pitch, last seen (radians) */
    double look_fwd0, look_fwd; /* view direction (world yaw) when first seen and last seen this Look */
    unsigned look_turns, look_mismatch, look_view_frames;
    int returned;          /* the idle return behind Ed has happened since the last mouse move */
    DWORD last_move_tick;  /* GetTickCount of the last mouse move on either axis */
    /* cutscenes / scripted camera */
    int in_cine;           /* the mouse camera is paused: the game's camera is in a scripted state */
    DWORD cine_clear_tick; /* GetTickCount when the camera state first read normal again (0 = not yet) */
};
static struct camera_state *S;

#define g_world         (S->world)
#define g_omega         (S->omega)
#define g_active        (S->active)
#define g_have_written  (S->have_written)
#define g_last_cam      (S->last_cam)
#define g_last_written  (S->last_written)
#define g_enabled_rt    (S->enabled_rt)
#define g_prev_toggle   (S->prev_toggle)
#define g_qpf           (S->qpf)
#define g_prev_qpc      (S->prev_qpc)
#define g_stat_t0       (S->stat_t0)
#define g_polls         (S->polls)
#define g_writes        (S->writes)
#define g_fails         (S->fails)
#define g_look_frames   (S->look_frames)
#define g_sum_dx        (S->sum_dx)
#define g_sum_dy        (S->sum_dy)
#define g_tilt          (S->tilt)
#define g_tilt_e0       (S->tilt_e0)
#define g_tilt_frames   (S->tilt_frames)
#define g_tilt_skips    (S->tilt_skips)
#define g_yaw_sync      (S->yaw_sync)
#define g_yaw_max       (S->yaw_max)
#define g_last_dx_tick  (S->last_dx_tick)
#define g_stuck_s       (S->stuck_s)
#define g_prev_gap      (S->prev_gap)
#define g_prev_view_qpc (S->prev_view_qpc)
#define g_held          (S->held)
#define g_followed_small (S->followed_small)
#define g_followed_big  (S->followed_big)
#define g_max_small_step (S->max_small_step)
#define g_view_yaw      (S->view_yaw)

/* ------------------------------------------------------------------ */
/* camera control (game thread)                                         */
/* ------------------------------------------------------------------ */

#define TWO_PI 6.283185307179586
#define DEG    (3.141592653589793 / 180.0)

static double wrap_pi(double a) /* to [-pi, pi) */
{
    a = fmod(a + 3.141592653589793, TWO_PI);
    if (a < 0)
        a += TWO_PI;
    return a - 3.141592653589793;
}

/* The camera's height angle from the default and the mouse tilt, within PitchMin/MaxDeg (radians) */
static double direct_elevation(void)
{
    double lo = cfg.pitch_min_deg * DEG, hi = cfg.pitch_max_deg * DEG;
    double e = cfg.base_pitch_deg * DEG + g_tilt;
    return e < lo ? lo : e > hi ? hi : e;
}

/* Direct camera pose from the current pivot, distance, drawn yaw and mouse pitch, plus 'climb' (radians,
   added to the height angle; 0 = none). Y from the pivot to the camera, X horizontal to the side,
   Z = X x Y (camera up), C = position. */
static void direct_pose(double X[3], double Y[3], double Z[3], double C[3], double dist, double climb)
{
    double e = direct_elevation() + climb;
    e = e < -89.0 * DEG ? -89.0 * DEG : e > 89.0 * DEG ? 89.0 * DEG : e;
    double cy = cos(g_view_yaw), sy = sin(g_view_yaw), ce = cos(e), se = sin(e);
    Y[0] = ce * cy;
    Y[1] = ce * sy;
    Y[2] = se;
    X[0] = sy;
    X[1] = -cy;
    X[2] = 0.0;
    Z[0] = X[1] * Y[2] - X[2] * Y[1];
    Z[1] = X[2] * Y[0] - X[0] * Y[2];
    Z[2] = X[0] * Y[1] - X[1] * Y[0];
    for (int i = 0; i < 3; i++)
        C[i] = S->piv[i] + Y[i] * dist;
}

/* Write a pose into the game camera: the camera object's world matrix (+0x04 position, +0x10 and +0x34
   3x3) and the game's own camera position that its camera logic works from (camera actor's mechanics
   block +0x12C; measured trailing the drawn view by 2-5 units and 10-40 degrees when not synced). */
#define MECH_CAM_POS 0x12Cu
static unsigned g_local_syncs; /* not kept across reloads: only for the 5 s log line */
static unsigned g_coll_rejected, g_coll_log_n; /* wall checks ignored (off our line of sight); detail lines logged */
static DWORD g_coll_log_tick, g_approach_tick;
static unsigned g_sweep_hits, g_sweep_calls, g_sweep_log_n; /* camera collision sweeps (5 s log line) */
static DWORD g_sweep_log_tick;
static double g_sweep_tmin = 1.0;
/* climb (not kept across reloads: it settles again within a second) */
static double g_climb, g_climb_target; /* height angle added now / being eased towards (radians) */
static unsigned g_climb_frames, g_climb_starts, g_climb_none;
static unsigned g_ed_sphere_hits; /* camera hits found only by Ed's sphere (5 s log line) */
static unsigned g_ed_sector_hits; /* camera hits found only in Ed's sector (5 s log line) */
static uint8_t g_sweep_last[0x80]; /* last hit's result block, for the log */
static int write_game_camera(uintptr_t cam_m, uintptr_t actor, const double X[3], const double Y[3],
                             const double Z[3], const double C[3])
{
    if (!mem_ok(cam_m, 0x58, WRITE_FLAGS))
        return 0;
    int ok = 1;
    uintptr_t mech = rd32(actor + 0x14, &ok);
    /* SyncCameraPosition=0: only the direction is written. The game then places its camera itself, and
       its own wall handling keeps working (it misses a wall when its camera starts the frame behind it). */
    int pos = cfg.sync_cam_position;
    if (pos && ok && mem_ok(mech + MECH_CAM_POS, 12, WRITE_FLAGS)) {
        float p[3] = {(float)C[0], (float)C[1], (float)C[2]};
        memcpy((void *)(mech + MECH_CAM_POS), p, sizeof p);
    }
    float m[21];
    for (int i = 0; i < 3; i++) {
        m[i] = (float)C[i];
        m[3 + i] = (float)X[i];
        m[6 + i] = (float)Y[i];
        m[9 + i] = (float)Z[i];
    }
    memcpy(m + 12, m + 3, 9 * sizeof(float)); /* second 3x3 holds the same values */
    if (pos)
        memcpy((void *)(cam_m + 4), m, sizeof m);
    else
        memcpy((void *)(cam_m + 0x10), m + 3, 18 * sizeof(float));
    /* The camera object's other matrix ([cam+0x20], inside the camera actor's first data block, same
       layout): the pose the game's camera logic keeps for itself. Measured trailing the drawn view by
       up to 80 degrees and ~0.5 s when not synced, matching when Ed's movement keys go wrong. */
    if (cfg.sync_local_matrix) {
        uintptr_t cam = rd32(rd32(ADDR_CAM_SLOTS, &ok), &ok);
        uintptr_t loc = rd32(cam + 0x20, &ok);
        uintptr_t d3 = rd32(actor + 0x00, &ok);
        if (ok && loc == d3 + 0x18 && loc != cam_m && mem_ok(loc, 0x58, WRITE_FLAGS)) {
            if (pos)
                memcpy((void *)(loc + 4), m, sizeof m);
            else
                memcpy((void *)(loc + 0x10), m + 3, 18 * sizeof(float));
            g_local_syncs++;
        }
    }
    return 1;
}

static void report_stats(void)
{
    DWORD now = GetTickCount();
    if (g_stat_t0 == 0)
        g_stat_t0 = now;
    if (now - g_stat_t0 < 5000)
        return;
    tlog("last %.1fs: mouse reads %u, angle writes %u, pointer failures %u, look-mode frames %u, "
         "mouse dx %ld dy %ld, world angle %.1f deg, active %d, enabled %d, "
         "tilt %+.1f deg (game elevation %.1f), view frames changed %u, skipped %u, max turn ahead %.1f deg",
         (now - g_stat_t0) / 1000.0, g_polls, g_writes, g_fails, g_look_frames, g_sum_dx, g_sum_dy,
         g_world / DEG, g_active, g_enabled_rt, g_tilt / DEG, g_tilt_e0 / DEG, g_tilt_frames, g_tilt_skips,
         g_yaw_max / DEG);
    if (S->direct_frames)
        tlog("  direct camera: %u frames, wall pull-in %u frames, distance now %.2f, game camera synced %u "
             "(+%u at mouse read), local matrix %u, off-line wall checks ignored %u",
             S->direct_frames, S->coll_frames, S->dist_cur, S->sync_frames, S->early_syncs, g_local_syncs,
             g_coll_rejected);
    if (g_sweep_calls)
        tlog("    camera collision: %u sweeps, %u hits, closest %.2f of the way", g_sweep_calls, g_sweep_hits,
             g_sweep_hits ? g_sweep_tmin : 1.0);
    if (g_climb_frames || g_climb_none)
        tlog("    climb: %u frames climbed (%u starts), %u blocked frames with no open height, now %+.1f deg",
             g_climb_frames, g_climb_starts, g_climb_none, g_climb / DEG);
    g_climb_frames = g_climb_starts = g_climb_none = 0;
    if (g_ed_sector_hits || g_ed_sphere_hits)
        tlog("    camera collision: nearest hit from Ed's sector %u times, from Ed's sphere %u times", g_ed_sector_hits,
             g_ed_sphere_hits);
    g_ed_sector_hits = g_ed_sphere_hits = 0;
    g_sweep_calls = g_sweep_hits = g_sweep_log_n = 0;
    g_sweep_tmin = 1.0;
    g_local_syncs = g_coll_rejected = g_coll_log_n = 0; /* up to 50 wall-check lines per 5 s */
    S->direct_frames = S->coll_frames = S->sync_frames = S->early_syncs = 0;
    if (S->look_turns || S->look_view_frames || S->look_mismatch)
        tlog("  mouse look: Ed turned %u frames, view tilted %u frames (mouse pitch %+.1f deg on the game's %+.1f), "
             "heading mismatches %u",
             S->look_turns, S->look_view_frames, S->look_dp / DEG, S->look_game_pitch / DEG, S->look_mismatch);
    S->look_turns = S->look_view_frames = S->look_mismatch = 0;
    if (g_held || g_followed_small || g_followed_big)
        tlog("  game moved the camera target: held back %u, followed small %u, followed big (Camera Angle key) %u, "
             "largest small step %.1f deg",
             g_held, g_followed_small, g_followed_big, g_max_small_step / DEG);
    g_stat_t0 = now;
    g_yaw_max = 0.0;
    g_held = g_followed_small = g_followed_big = 0;
    g_max_small_step = 0.0;
    g_polls = g_writes = g_fails = g_look_frames = g_tilt_frames = g_tilt_skips = 0;
    g_sum_dx = g_sum_dy = 0;
}

/* ------------------------------------------------------------------ */
/* mouse look in Look mode (first person)                               */
/* ------------------------------------------------------------------ */

/* Ed's heading: world angle in radians (0..2pi) in his dynamics block ([[Ed+4]+8] + 0x184), equal to the angle
   of his matrix's first row. The game rebuilds his matrix from it every frame, and in Look mode it builds the
   first-person view from his matrix (view yaw = heading - 90 deg) in the same frame, so writing it at the
   mouse read turns Ed and the view at once. (Writing his matrix, or the camera's, is undone the next frame.) */
#define ED_DYN_HEADING 0x184u

/* The actions that turn and tilt the Look view: the movement actions (Button_*: movement keys, pad, stick; in
   Look they turn Ed instead of moving him) and Look's own (BT_Camera_Look*: those plus the arrow keys). With
   LookKeys=0 they are switched off for the duration of each Look, so only the mouse moves the view (switching
   off only the BT_ ones left the movement keys turning Ed): their keyword pointer is set to NULL, which the game's input code evaluates as "not pressed" (as
   for its own empty actions), and put back afterwards. Kept in this copy of the core only (not the state
   block): on a reload the new core starts before the old one shuts down, and the old one restores them. */
static const char *const LOOK_KEY_ACTIONS[] = {"Button_Left",        "Button_Right",        "Button_Up",
                                               "Button_Down",        "BT_Camera_LookLeft",  "BT_Camera_LookRight",
                                               "BT_Camera_LookUp",   "BT_Camera_LookDown"};
#define N_LOOK_KEYS (int)(sizeof LOOK_KEY_ACTIONS / sizeof LOOK_KEY_ACTIONS[0])
static uintptr_t g_keys_action[N_LOOK_KEYS], g_keys_kw[N_LOOK_KEYS];
static int g_keys_off;

static uintptr_t action_by_script_name(const char *name)
{
    int ok = 1;
    uint32_t n = (uint32_t)rd32(ADDR_ACTION_COUNT, &ok);
    uintptr_t t = rd32(ADDR_ACTION_TABLE, &ok);
    if (!ok || !t || n > 4096 || !mem_ok(t, n * ACTION_STRIDE, READ_FLAGS))
        return 0;
    size_t len = strlen(name) + 1;
    for (uint32_t i = 0; i < n; i++) {
        uintptr_t s = *(volatile uint32_t *)(t + i * ACTION_STRIDE + 8);
        if (s && mem_ok(s, len, READ_FLAGS) && memcmp((const void *)s, name, len) == 0)
            return t + i * ACTION_STRIDE;
    }
    return 0;
}

static void look_keys_off(void)
{
    if (g_keys_off)
        return;
    g_keys_off = 1;
    int n = 0;
    for (int i = 0; i < N_LOOK_KEYS; i++) {
        uintptr_t a = action_by_script_name(LOOK_KEY_ACTIONS[i]);
        g_keys_action[i] = g_keys_kw[i] = 0;
        if (!a || !mem_ok(a, ACTION_STRIDE, WRITE_FLAGS) || !*(volatile uint32_t *)(a + 4))
            continue;
        g_keys_action[i] = a;
        g_keys_kw[i] = *(volatile uint32_t *)(a + 4);
        *(volatile uint32_t *)(a + 4) = 0;
        n++;
    }
    static int logged;
    if (!logged || n != N_LOOK_KEYS) {
        logged = 1;
        tlog("mouse look: %d of %d Look key actions switched off while looking", n, N_LOOK_KEYS);
    }
}

static void look_keys_on(void)
{
    if (!g_keys_off)
        return;
    g_keys_off = 0;
    for (int i = 0; i < N_LOOK_KEYS; i++) {
        uintptr_t a = g_keys_action[i];
        if (a && mem_ok(a, ACTION_STRIDE, WRITE_FLAGS) && *(volatile uint32_t *)(a + 4) == 0)
            *(volatile uint32_t *)(a + 4) = (uint32_t)g_keys_kw[i];
        g_keys_action[i] = g_keys_kw[i] = 0;
    }
}

/* The game's first-person camera is in place: it sits at Ed's head, not out behind him (Look mode switches
   over within a frame or two). */
static int look_camera_ready(uintptr_t cam_m, uintptr_t tgt_m)
{
    if (!mem_ok(cam_m, 0x58, READ_FLAGS))
        return 0;
    double px = rdf(cam_m + 4) - rdf(tgt_m + 4), py = rdf(cam_m + 8) - rdf(tgt_m + 8);
    return px * px + py * py < 1.0;
}

static float g_head_written = -1.0f; /* heading this copy of the core wrote last (-1 = none) */

static void look_mouse(LONG dx, LONG dy, uintptr_t cam_m, uintptr_t target, uintptr_t tgt_m)
{
    if (!S->in_look) {
        S->in_look = 1;
        S->look_seen = 0;
        S->look_dp = 0.0; /* the game starts each Look level-ish (-9 deg); so does the mouse */
    }
    if (!cfg.mouse_look) {
        look_keys_on();
        return;
    }
    if (cfg.look_keys)
        look_keys_on();
    else
        look_keys_off();
    if (look_camera_ready(cam_m, tgt_m)) {
        double Y[3] = {rdf(cam_m + 0x1C), rdf(cam_m + 0x20), rdf(cam_m + 0x24)}; /* view looks along -Y */
        double fz = -Y[2];
        S->look_game_pitch = asin(fz > 1.0 ? 1.0 : fz < -1.0 ? -1.0 : fz);
        S->look_fwd = atan2(-Y[1], -Y[0]);
        if (!S->look_seen) {
            S->look_seen = 1;
            S->look_fwd0 = S->look_fwd;
        }
    }

    /* left/right: turn Ed. Same direction and sign rules as the third-person turn (InvertX applies):
       there a positive step turns the view's direction the same way. */
    if (dx != 0) {
        int ok = 1;
        uintptr_t dyn = rd32(rd32(target + 4, &ok) + 8, &ok);
        uintptr_t h = dyn + ED_DYN_HEADING;
        if (ok && mem_ok(h, 4, WRITE_FLAGS)) {
            double head = rdf(h);
            double face = atan2(rdf(tgt_m + 0x14), rdf(tgt_m + 0x10)); /* Ed's first matrix row */
            /* the field is Ed's heading: it matches his matrix, or is still what was written here last (his
               matrix can trail a fast mouse turn by more than 10 degrees) */
            if (fabs(wrap_pi(head - face)) < 10.0 * DEG || rdf(h) == g_head_written) {
                double step = dx * cfg.look_sens_deg * DEG * (cfg.invert_x ? -1.0 : 1.0);
                double nh = fmod(head + step, TWO_PI);
                if (nh < 0.0)
                    nh += TWO_PI;
                *(volatile float *)h = (float)nh;
                g_head_written = (float)nh;
                S->look_turns++;
            } else if (S->look_mismatch++ == 0) {
                tlog("mouse look: Ed's heading field (%.1f deg) doesn't match his facing (%.1f deg); not turning him",
                     head / DEG, face / DEG);
            }
        }
    }

    /* up/down: the view's pitch on top of the game's own (its keys, with LookKeys=1); mouse down looks down,
       as in the third-person tilt (InvertY applies). Drawn only: see apply_look_view. */
    if (dy != 0) {
        double lo = cfg.look_pitch_min_deg * DEG - S->look_game_pitch;
        double hi = cfg.look_pitch_max_deg * DEG - S->look_game_pitch;
        if (lo > 0.0)
            lo = 0.0;
        if (hi < 0.0)
            hi = 0.0;
        double p = S->look_dp - dy * cfg.look_sens_deg * DEG * (cfg.invert_y ? -1.0 : 1.0);
        S->look_dp = p < lo ? lo : p > hi ? hi : p;
    }
}

/* Look mode has ended: if Ed was turned while looking, put the third-person camera behind the direction he
   now looks, so play carries on where you were looking. */
static void look_end(void)
{
    S->in_look = 0;
    look_keys_on();
    if (!cfg.mouse_look || !cfg.look_sets_camera || !S->look_seen ||
        fabs(wrap_pi(S->look_fwd - S->look_fwd0)) < 1.0 * DEG)
        return;
    g_world = wrap_pi(S->look_fwd + 3.141592653589793);
    g_view_yaw = g_world;
    g_omega = 0.0;
    g_active = 1;
    g_have_written = 0;
    g_yaw_sync = 1;
    g_last_dx_tick = GetTickCount(); /* ReturnDelaySeconds counts from here */
    S->last_move_tick = g_last_dx_tick;
    S->returned = 0;
    S->have_piv = 0;
    tlog("mouse look: camera placed behind the look direction (%.1f deg)", S->look_fwd / DEG);
}

/* ------------------------------------------------------------------ */
/* cutscenes and scripted cameras                                       */
/* ------------------------------------------------------------------ */

/* The camera's state, an int at +0x98 of a settings set (set +0x04 of the camera data block is the current one;
   the game's camera-info display reads it through 0x426EF0 and names it; scripts set it through 0x426F00).
   0 Normal, 1 Free, 2 Doom, 3 Fixed Target, 5 Apex Camera, 6 Fixed Camera, 0x65 Computed Normal,
   0x68 Failure Visibility, 0x69 Failure Vis (No cut). Seen in play: Doom = Look mode, Fixed Target = dialogue and free play,
   Computed Normal flickers with Normal. Not yet seen in a cutscene: the log lines below ("camera watch") record
   what changes when one plays, so the rule can be tuned. See docs/research/08-cutscene-research.md. */
#define SET_CAM_STATE 0x98u
/* The player's superobject (Ed), set when a level loads (0x40E7E2). In cutscenes the camera's target
   ([data+0x10]) is another character: seen pointing at the one who speaks, as in the dialogue global 0x4ED634. */
#define ADDR_PLAYER 0x8BD7B4u
static const char *cam_state_name(int32_t m)
{
    switch (m) {
    case 0: return "Normal";
    case 1: return "Free";
    case 2: return "Doom";
    case 3: return "Fixed Target";
    case 5: return "Apex Camera";
    case 6: return "Fixed Camera";
    case 0x65: return "Computed Normal";
    case 0x68: return "Failure Visibility";
    case 0x69: return "Failure Vis (No cut)";
    default: return "unknown";
    }
}

/* the states in which the player steers the camera (gameplay); any other is the game's own scripted shot.
   Fixed Target (3) counts as gameplay: it is used for dialogue, but also for minutes of free play in one mission
   (the game's camera parked high up while Ed walks about), so it can't mark a cutscene. */
static int cam_state_is_play(int32_t m) { return m == 0 || m == 2 || m == 3 || m == 0x65 || m == 0x68 || m == 0x69; }

/* Research aid, always on and cheap: logs when the camera's state words, its target object or the camera
   data block's flag words change (at most 30 lines per 5 s), so the first real cutscene shows its signature. */
static uint32_t g_cw_last[8];
static int g_cw_have;
static unsigned g_cw_lines;
static DWORD g_cw_t0;
static void cine_watch(uintptr_t set1, uintptr_t data, uintptr_t target)
{
    if (!mem_ok(set1 + 0x90, 0x14, READ_FLAGS) || !mem_ok(data + 0xC4, 8, READ_FLAGS))
        return;
    uint32_t v[8];
    int pok = 1;
    v[0] = *(volatile uint32_t *)(set1 + 0x90);
    v[1] = *(volatile uint32_t *)(set1 + 0x94);
    v[2] = *(volatile uint32_t *)(set1 + SET_CAM_STATE);
    v[3] = *(volatile uint32_t *)(set1 + 0x9C);
    v[4] = *(volatile uint32_t *)(set1 + 0xA0);
    v[5] = (uint32_t)target;
    v[6] = *(volatile uint32_t *)(data + 0xC4); /* two flag words, +0xC4 and +0xC6 */
    v[7] = *(volatile uint16_t *)(data + 0xC8);
    DWORD now = GetTickCount();
    if (now - g_cw_t0 >= 5000) {
        g_cw_t0 = now;
        g_cw_lines = 0;
    }
    if (g_cw_have && memcmp(v, g_cw_last, sizeof v) != 0 && g_cw_lines < 30) {
        g_cw_lines++;
        tlog("camera watch: state %ld (%s), set+0x90 %08lX, +0x94 %08lX, +0x9C %08lX, +0xA0 %08lX, target %08lX%s, "
             "data+0xC4 %08lX, +0xC8 %04lX, Ed %08lX",
             (long)(int32_t)v[2], cam_state_name((int32_t)v[2]), (unsigned long)v[0], (unsigned long)v[1],
             (unsigned long)v[3], (unsigned long)v[4], (unsigned long)v[5], v[5] != g_cw_last[5] ? " (changed)" : "",
             (unsigned long)v[6], (unsigned long)v[7], (unsigned long)rd32(ADDR_PLAYER, &pok));
    }
    memcpy(g_cw_last, v, sizeof v);
    g_cw_have = 1;
}

/* 1 while the mouse camera stands aside for a cutscene or scripted camera (PauseInCutscenes): when the camera's
   state is one never seen in play, or its target is not Ed. Then nothing is
   written to the game's camera, the drawn view is the game's own, and the mouse is ignored. It resumes 0.3 s
   after the camera is back in a gameplay state; the next mouse move then takes over from where the game's
   camera is, so there is no jump. */
static int cine_check(uintptr_t set1, uintptr_t data, uintptr_t target)
{
    cine_watch(set1, data, target);
    int32_t m = 0;
    int scripted = 0, ok = 1;
    uintptr_t player = rd32(ADDR_PLAYER, &ok);
    if (cfg.cine_pause && mem_ok(set1 + SET_CAM_STATE, 4, READ_FLAGS)) {
        m = *(volatile int32_t *)(set1 + SET_CAM_STATE);
        scripted = !cam_state_is_play(m);
        /* The camera looks at someone other than Ed. That alone is not a cutscene: standing on some platforms
           the game's Normal camera turns to another object while the player still steers Ed (seen: state 0,
           set+0x90 0x80000001, for as long as Ed stands there). Cutscenes seen so far turn the target away
           with the state already scripted (3) or with bit 0x04000000 of set+0x90 set, then go to state 3. */
        if (ok && player && target && target != player && mem_ok(set1 + 0x90, 4, READ_FLAGS) &&
            ((m != 0 && m != 0x65) || (*(volatile uint32_t *)(set1 + 0x90) & 0x04000000u)))
            scripted = 2;
    }
    DWORD now = GetTickCount();
    if (scripted) {
        S->cine_clear_tick = 0;
        if (!S->in_cine) {
            S->in_cine = 1;
            g_active = 0;
            g_tilt = 0.0;
            g_omega = 0.0;
            S->have_piv = 0;
            S->in_look = 0;
            look_keys_on();
            tlog("camera state %ld (%s)%s: cutscene or scripted camera, mouse camera paused", (long)m,
                 cam_state_name(m), scripted == 2 ? ", target is not Ed" : "");
        }
        return 1;
    }
    if (!S->in_cine)
        return 0;
    if (!S->cine_clear_tick)
        S->cine_clear_tick = now ? now : 1;
    if (now - S->cine_clear_tick < 300)
        return 1;
    S->in_cine = 0;
    S->cine_clear_tick = 0;
    S->have_piv = 0;
    g_last_dx_tick = S->last_move_tick = now;
    tlog("camera state %ld (%s): mouse camera resumes at the next mouse move", (long)m, cam_state_name(m));
    return 0;
}

/* The object the mouse camera turns around: Ed ([ADDR_PLAYER]), even when the game's own camera looks at
   something else outside a cutscene (some platforms). Falls back to the game camera's target. */
static int g_focus_other; /* logged once per change */
static uintptr_t cam_focus(uintptr_t target)
{
    int ok = 1;
    uintptr_t player = rd32(ADDR_PLAYER, &ok);
    uintptr_t pm = player ? rd32(player + 0x24, &ok) : 0;
    if (!ok || !player || !mem_ok(pm + 4, 20, READ_FLAGS))
        return target;
    return player;
}

static void on_mouse_frame(LONG dx, LONG dy)
{
    g_polls++;
    g_sum_dx += dx;
    g_sum_dy += dy;
    report_stats();

    int down = (GetAsyncKeyState(cfg.toggle_vk) & 0x8000) != 0;
    if (down && !g_prev_toggle) {
        g_enabled_rt = !g_enabled_rt;
        g_active = 0;
        g_tilt = 0.0;
        tlog("mouse camera switched %s", g_enabled_rt ? "ON" : "OFF");
    }
    g_prev_toggle = down;
    if (!g_enabled_rt) {
        look_keys_on();
        return;
    }
    if (cfg.cam_angle_vk && (GetAsyncKeyState(cfg.cam_angle_vk) & 0x8000))
        S->cam_key_tick = GetTickCount();

    int ok = 1;
    uintptr_t table = rd32(ADDR_CAM_SLOTS, &ok);
    uintptr_t cam = rd32(table, &ok);
    uintptr_t actor = rd32(cam + 0x04, &ok);
    uintptr_t data = rd32(actor + 0x10, &ok);
    uintptr_t set1 = rd32(data + 0x04, &ok);
    uintptr_t set3 = rd32(data + 0x0C, &ok);
    uintptr_t target = rd32(data + 0x10, &ok);
    uintptr_t cam_m = rd32(cam + 0x24, &ok);
    uintptr_t tgt_m = rd32(target + 0x24, &ok);
    /* frame time, for the turn-rate estimate */
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_qpf.QuadPart)
        QueryPerformanceFrequency(&g_qpf);
    double dt = g_prev_qpc.QuadPart ? (double)(now.QuadPart - g_prev_qpc.QuadPart) / g_qpf.QuadPart : 1.0 / 60;
    g_prev_qpc = now;
    if (dt <= 0.0 || dt > 0.25)
        dt = 1.0 / 60;

    if (!ok || !mem_ok(cam_m + 4, 12, READ_FLAGS) || !mem_ok(tgt_m + 4, 20, READ_FLAGS) ||
        !mem_ok(set1 + SET_LOOK_FLAG, 4, READ_FLAGS) ||
        !mem_ok(set1 + SET_ORBIT_ANGLE, 4, WRITE_FLAGS) || !mem_ok(set3 + SET_ORBIT_ANGLE, 4, WRITE_FLAGS)) {
        g_fails++;
        g_active = 0;
        look_keys_on();
        return;
    }

    if (cam != g_last_cam) {
        tlog("camera object %08X (settings %08X / %08X, target %08X)", (unsigned)cam, (unsigned)set1,
             (unsigned)set3, (unsigned)target);
        g_last_cam = cam;
        g_active = 0;
        g_tilt = 0.0;
        S->have_piv = 0;
        S->in_look = 0;
        look_keys_on();
    }

    if (cine_check(set1, data, target))
        return; /* cutscene or scripted camera: the game's camera, untouched */
    {
        uintptr_t f = cam_focus(target);
        int other = f != target;
        if (other != g_focus_other) {
            g_focus_other = other;
            tlog(other ? "game camera looks at %08X (not a cutscene): mouse camera keeps turning around Ed"
                       : "game camera looks at Ed again (%08X)", (unsigned)target);
        }
        if (other) {
            target = f;
            tgt_m = rd32(target + 0x24, &ok);
        }
    }

    /* Look mode (first person): the game's camera, turned by the mouse through Ed (MouseLook). (A
       camera-near-Ed distance check alone was tried and removed: it fired falsely when collisions pulled the
       camera in.) */
    if (rdf(set1 + SET_LOOK_FLAG) != 0.0f) {
        g_look_frames++;
        g_omega = 0.0; /* keep g_world and g_tilt, so the camera returns to the mouse view after Look */
        look_mouse(dx, dy, cam_m, target, tgt_m);
        return;
    }
    if (S->in_look)
        look_end();

    /* Tilt: + mouse down (dy > 0) raises the camera, so the view looks further down.
       Same limits as apply_tilt(): the result stays within [PitchMin, PitchMax], but a game
       elevation that is already outside that range is never forced back into it. */
    if (cfg.tilt_sens_deg > 0.0 && dy != 0) {
        double t = g_tilt + dy * cfg.tilt_sens_deg * DEG * (cfg.invert_y ? -1.0 : 1.0);
        double lo = cfg.pitch_min_deg * DEG - g_tilt_e0, hi = cfg.pitch_max_deg * DEG - g_tilt_e0;
        if (lo > 0.0)
            lo = 0.0;
        if (hi < 0.0)
            hi = 0.0;
        g_tilt = t < lo ? lo : t > hi ? hi : t;
    }

    /* The game's target angle is relative to Ed's facing (task 3 tests):
       world camera angle around Ed = target + Ed facing + BehindAngle (98.6 deg; target 0 = behind Ed). */
    double cx = rdf(cam_m + 4), cy = rdf(cam_m + 8);
    double ex = rdf(tgt_m + 4), ey = rdf(tgt_m + 8);
    double face = atan2(rdf(tgt_m + 0x14), rdf(tgt_m + 0x10)); /* Ed's first rotation row */
    double behind = cfg.behind_deg * DEG;
    float game_angle = rdf(set1 + SET_ORBIT_ANGLE);
    double step = dx * cfg.sens_deg * DEG * (cfg.invert_x ? -1.0 : 1.0); /* + = mouse right turns view right */

    if (!g_active) {
        if (dx == 0)
            return;
        g_world = atan2(cy - ey, cx - ex); /* start from where the camera is now: no jump */
        g_omega = 0.0;
        g_active = 1;
        g_have_written = 0;
        g_yaw_sync = 1;
        g_view_yaw = g_world;
        S->have_piv = 0;
        tlog("mouse took over the camera at world angle %.1f deg (Ed facing %.1f deg)", g_world / DEG,
             face / DEG);
    } else if (dx == 0 && g_have_written && game_angle != 0.0f &&
               fabs(wrap_pi(game_angle - g_last_written)) > 1e-3) {
        /* The game changed the target angle since our last write. Two causes:
           - the Camera Angle key (held now or within 0.6 s) -> follow at once;
           - the game's automatic swing back behind Ed -> ignored (our write below puts the mouse
             angle back) until the mouse has been still for ReturnDelaySeconds.
           Step size can't tell them apart: the swing-back was measured jumping 3-30+ degrees. */
        double change = fabs(wrap_pi(game_angle - g_last_written));
        double idle_s = (GetTickCount() - g_last_dx_tick) / 1000.0;
        int big = GetTickCount() - S->cam_key_tick < 600;
        if (big || idle_s >= cfg.return_delay_s) {
            if (big)
                g_followed_big++;
            else {
                g_followed_small++;
                if (change > g_max_small_step)
                    g_max_small_step = change;
            }
            g_world = game_angle + face + behind; /* follow the game */
            g_yaw_sync = 0;                       /* and let it glide there, no instant snap */
        } else {
            g_held++;
            if (change > g_max_small_step)
                g_max_small_step = change;
        }
    }

    /* Idle return: once per idle period, ReturnDelaySeconds after the last mouse move (either axis), glide
       back behind Ed (game target angle 0) and to the default height (tilt 0). After that the game's own
       swing-back is followed as above. */
    if (dx != 0 || dy != 0) {
        S->returned = 0;
        S->last_move_tick = GetTickCount();
    } else if (!S->returned && cfg.return_delay_s > 0.0 && (GetTickCount() - S->last_move_tick) / 1000.0 >= cfg.return_delay_s) {
        S->returned = 1;
        g_world = wrap_pi(face + behind);
        g_omega = 0.0;
        g_yaw_sync = 0; /* glide, no instant snap */
        tlog("mouse idle %.1f s: camera returning behind Ed (%.1f deg) and to default height (tilt was %+.1f deg)",
             cfg.return_delay_s, g_world / DEG, g_tilt / DEG);
    }
    if (S->returned)
        g_tilt *= exp(-dt / 0.15); /* same 0.15 s glide as the yaw */

    g_world = wrap_pi(g_world + step);
    g_view_yaw = wrap_pi(g_view_yaw + step); /* mouse turns are drawn at once, never smoothed */

    /* Early sync: the game reads the mouse at the start of its frame, before it moves Ed, so put this
       frame's view (new mouse turn and tilt) into its camera now: Ed steers by it this same frame. */
    if (cfg.direct_camera && cfg.sync_game_camera && S->have_piv) {
        double X[3], Y[3], Z[3], C[3];
        direct_pose(X, Y, Z, C, cfg.cam_distance, 0.0); /* full distance: see build_direct_view */
        if (write_game_camera(cam_m, actor, X, Y, Z, C))
            S->early_syncs++;
    }
    if (dx != 0)
        g_last_dx_tick = GetTickCount();

    /* Lead: aim ahead by turn rate x LeadSeconds to cancel the game's camera smoothing delay.
       It fades to zero once the mouse stops, so the camera settles exactly at g_world. */
    g_omega += (step / dt - g_omega) * 0.35;
    /* (not needed when the game camera is synced to the drawn view every frame: it has no lag to hide) */
    double lead = (cfg.direct_camera && cfg.sync_game_camera) ? 0.0 : g_omega * cfg.lead_s;
    double max_lead = 60.0 * DEG;
    if (lead > max_lead)
        lead = max_lead;
    if (lead < -max_lead)
        lead = -max_lead;

    double game_target = fmod(g_world + lead - face - behind, TWO_PI);
    if (game_target <= 0.0)
        game_target += TWO_PI;
    float w = (float)game_target;
    if (w == 0.0f)
        w = 1e-4f;
    *(volatile float *)(set1 + SET_ORBIT_ANGLE) = w;
    *(volatile float *)(set3 + SET_ORBIT_ANGLE) = w;
    g_last_written = w;
    g_have_written = 1;
    g_writes++;
}

/* ------------------------------------------------------------------ */
/* tilt: render-only view rotation (runs on the game thread, per frame) */
/* ------------------------------------------------------------------ */

/*
 * The camera world matrix W ([cam+0x24], same layout as the view block below) stores three axis
 * triplets X, Y, Z at +0x10/+0x1C/+0x28 with X x Y = Z, and the position P at +0x04. X is the
 * camera's horizontal side axis and Y points from the aim point back to the camera (the camera
 * looks along -Y). Measured live, the view matrix the game builds from it is the inverse followed
 * by the axis swap (x, y, z) -> (x, z, -y):
 *     view triplet j = (X[j], Z[j], -Y[j])        for j = 0, 1, 2
 *     view position  = (-X.P, -Z.P, Y.P)
 * View block (0x58 bytes): +0x00 type, +0x04 position, +0x10 3x3, +0x34 second 3x3 (same values).
 */
static void view_from_axes(const double X[3], const double Y[3], const double Z[3], const double P[3],
                           float pos[3], float rot[9])
{
    for (int j = 0; j < 3; j++) {
        rot[3 * j + 0] = (float)X[j];
        rot[3 * j + 1] = (float)Z[j];
        rot[3 * j + 2] = (float)-Y[j];
    }
    pos[0] = (float)-(X[0] * P[0] + X[1] * P[1] + X[2] * P[2]);
    pos[1] = (float)-(Z[0] * P[0] + Z[1] * P[1] + Z[2] * P[2]);
    pos[2] = (float)(Y[0] * P[0] + Y[1] * P[1] + Y[2] * P[2]);
}

/* 1 if the view block is exactly the one the game built from the camera's world matrix (X, Y, Z, P):
   only that view (the gameplay camera's) is ever changed. */
static int view_matches(const uint8_t *view, const double X[3], const double Y[3], const double Z[3],
                        const double P[3])
{
    float vpos[3], vrot[9];
    view_from_axes(X, Y, Z, P, vpos, vrot);
    const float *src_pos = (const float *)(view + 0x04);
    const float *src_rot = (const float *)(view + 0x10);
    const float *src_rot2 = (const float *)(view + 0x34);
    for (int i = 0; i < 3; i++)
        if (fabsf(vpos[i] - src_pos[i]) > 0.05f + 1e-4f * fabsf(src_pos[i]))
            return 0;
    for (int i = 0; i < 9; i++)
        if (fabsf(vrot[i] - src_rot[i]) > 2e-3f || fabsf(src_rot2[i] - src_rot[i]) > 1e-4f)
            return 0;
    return 1;
}

/* Look mode: draw the game's first-person view tilted by the mouse pitch, about the eye. The game's own
   pitch (its keys) stays underneath; the sum is held within LookPitchMin/MaxDeg. */
static void apply_look_view(uint8_t *view, uintptr_t cam_m, uintptr_t tgt_m)
{
    if (!cfg.mouse_look || !S->in_look || fabs(S->look_dp) < 1e-6 || !look_camera_ready(cam_m, tgt_m))
        return;
    const volatile float *w = (const volatile float *)(cam_m + 4);
    double P[3] = {w[0], w[1], w[2]};
    double X[3] = {w[3], w[4], w[5]};
    double Y[3] = {w[6], w[7], w[8]};
    double Z[3] = {w[9], w[10], w[11]};
    if (!view_matches(view, X, Y, Z, P)) {
        g_tilt_skips++;
        return;
    }
    double fz = -Y[2];
    double p0 = asin(fz > 1.0 ? 1.0 : fz < -1.0 ? -1.0 : fz); /* the game's pitch; the view looks along -Y */
    double lo = cfg.look_pitch_min_deg * DEG, hi = cfg.look_pitch_max_deg * DEG;
    if (p0 < lo)
        lo = p0;
    if (p0 > hi)
        hi = p0;
    double p = p0 + S->look_dp;
    p = p < lo ? lo : p > hi ? hi : p;
    /* raising the view by dp = lowering Y's elevation by dp: Y' = Y cos d + Z sin d, Z' = Z cos d - Y sin d
       with d = -dp (X x Y = Z; X is horizontal) */
    double d = -(p - p0), c = cos(d), s = sin(d);
    double Y2[3], Z2[3];
    for (int i = 0; i < 3; i++) {
        Y2[i] = Y[i] * c + Z[i] * s;
        Z2[i] = Z[i] * c - Y[i] * s;
    }
    float vpos[3], vrot[9];
    view_from_axes(X, Y2, Z2, P, vpos, vrot);
    memcpy(view + 0x04, vpos, sizeof vpos);
    memcpy(view + 0x10, vrot, sizeof vrot);
    memcpy(view + 0x34, vrot, sizeof vrot);
    S->look_view_frames++;
}

/* Critically damped spring towards target (no overshoot), frame-rate independent: the standard
   approximation of the exact solution (as in Unity's SmoothDamp). tau = smoothing time; 0 = locked. */
static double smooth_damp(double cur, double target, double *vel, double tau, double dt)
{
    if (tau <= 1e-4) {
        *vel = 0.0;
        return target;
    }
    double omega = 2.0 / tau, x = omega * dt;
    double ex = 1.0 / (1.0 + x + 0.48 * x * x + 0.235 * x * x * x);
    double change = cur - target;
    double temp = (*vel + omega * change) * dt;
    *vel = (*vel - omega * temp) * ex;
    return target + (change + temp) * ex;
}

/* The game's own 'move an object with collision' routine, which its camera uses: sweeps the object's
   collision sphere from one matrix to another (both: type, position, two copies of the 3x3) and reports the
   first contact. Returns 1 on a hit; out+8 = how far along the sweep it stopped (0..1). Found by watching
   which code writes the camera's position (TraceCameraWrites). Called only if its first bytes match. */
#define ADDR_SWEEP 0x43C070u
static const uint8_t SWEEP_SIG[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x70, 0xA0, 0xC0, 0xD6, 0x8B, 0x00};
static int g_sweep_ok = -1; /* -1 not checked yet, 0 no, 1 yes */

/* the sweep's two matrices: the object's own, moved to 'from' and to 'to' */
static void sweep_matrices(uint8_t m0[0x80], uint8_t m1[0x80], uintptr_t obj_m, const double from[3],
                           const double to[3])
{
    memset(m0, 0, 0x80);
    memcpy(m0, (const void *)obj_m, 0x58);
    memcpy(m1, m0, 0x80);
    float a[3] = {(float)from[0], (float)from[1], (float)from[2]};
    float b[3] = {(float)to[0], (float)to[1], (float)to[2]};
    memcpy(m0 + 4, a, sizeof a);
    memcpy(m1 + 4, b, sizeof b);
}

/* The sweep above tests only the walls of the object's own sector and the sectors that one lists: first it
   updates the object's sector from where the object really is ([obj+0x24]). The game's camera can sit far from
   Ed (seen: 18 units away, stuck, in another sector), so walls by Ed were missed and the view went through
   them. Its static pass can be run on its own with another sector: reset 0x4602B0, pass 0x43C8B0(sector, object,
   from, to, 1), result 0x460360(res) (returns 1 on a hit; res+0 = fraction). A sector is [[[obj+4]+0x24]+4].
   Nothing is written to the game's objects. */
#define ADDR_COLL_RESET  0x4602B0u
#define ADDR_COLL_PASS   0x43C8B0u
#define ADDR_COLL_RESULT 0x460360u
static const uint8_t COLL_RESET_SIG[] = {0x33, 0xC0, 0xC7, 0x05, 0xC0, 0xF0, 0x50, 0x00, 0x00, 0x00, 0x00, 0x40};
static const uint8_t COLL_PASS_SIG[] = {0x53, 0x55, 0x56, 0x57, 0xE8, 0x37, 0x40, 0xFE, 0xFF};
static const uint8_t COLL_RESULT_SIG[] = {0x55, 0x8B, 0xEC, 0x51, 0xA0, 0xF0, 0xF0, 0x50, 0x00};
static int g_sector_sweep_ok = -1;

static uintptr_t object_sector(uintptr_t obj)
{
    int ok = 1;
    uintptr_t rec = rd32(rd32(obj + 4, &ok) + 0x24, &ok);
    uintptr_t sec = ok ? rd32(rec + 4, &ok) : 0;
    return ok ? sec : 0;
}

/* 1 and *t = hit fraction, 0 = clear, -1 = not available */
static int sector_sweep(uintptr_t sector, uintptr_t obj, uintptr_t obj_m, const double from[3], const double to[3],
                        double *t)
{
    if (g_sector_sweep_ok < 0) {
        g_sector_sweep_ok =
            mem_ok(ADDR_COLL_RESET, sizeof COLL_RESET_SIG, READ_FLAGS) &&
            memcmp((const void *)ADDR_COLL_RESET, COLL_RESET_SIG, sizeof COLL_RESET_SIG) == 0 &&
            mem_ok(ADDR_COLL_PASS, sizeof COLL_PASS_SIG, READ_FLAGS) &&
            memcmp((const void *)ADDR_COLL_PASS, COLL_PASS_SIG, sizeof COLL_PASS_SIG) == 0 &&
            mem_ok(ADDR_COLL_RESULT, sizeof COLL_RESULT_SIG, READ_FLAGS) &&
            memcmp((const void *)ADDR_COLL_RESULT, COLL_RESULT_SIG, sizeof COLL_RESULT_SIG) == 0;
        tlog("camera collision: sector sweep routines %s", g_sector_sweep_ok ? "found" : "NOT found (different exe?)");
    }
    if (!g_sector_sweep_ok || !sector || !mem_ok(sector, 4, READ_FLAGS) || !mem_ok(obj_m, 0x58, READ_FLAGS) ||
        !mem_ok(obj, 0x30, READ_FLAGS))
        return -1;
    uint8_t m0[0x80] __attribute__((aligned(16))), m1[0x80] __attribute__((aligned(16)));
    uint8_t res[0x80] __attribute__((aligned(16)));
    sweep_matrices(m0, m1, obj_m, from, to);
    memset(res, 0, sizeof res);
    typedef void(__cdecl * reset_fn)(void);
    typedef void(__cdecl * pass_fn)(uintptr_t sector, uintptr_t obj, void *m_from, void *m_to, int mode);
    typedef char(__cdecl * result_fn)(void *res);
    ((reset_fn)ADDR_COLL_RESET)();
    ((pass_fn)ADDR_COLL_PASS)(sector, obj, m0, m1, 1);
    char hit = ((result_fn)ADDR_COLL_RESULT)(res);
    g_sweep_calls++;
    if (!hit)
        return 0;
    float r;
    memcpy(&r, res, sizeof r);
    if (!(r >= 0.0f && r <= 1.0f))
        return 0;
    *t = r;
    return 1;
}

/* 1 and *t = fraction (0..1) of the way from 'from' to 'to' where the object's sphere hits something,
   0 = clear, -1 = not available. obj_m = a matrix of the object, used for its orientation. */
static int object_sweep(uintptr_t cam, uintptr_t cam_m, const double from[3], const double to[3], double *t)
{
    if (g_sweep_ok < 0) {
        g_sweep_ok = mem_ok(ADDR_SWEEP, sizeof SWEEP_SIG, READ_FLAGS) &&
                     memcmp((const void *)ADDR_SWEEP, SWEEP_SIG, sizeof SWEEP_SIG) == 0;
        tlog("camera collision: game's sweep routine %s", g_sweep_ok ? "found" : "NOT found (different exe?)");
    }
    if (!g_sweep_ok || !mem_ok(cam_m, 0x58, READ_FLAGS) || !mem_ok(cam, 0x30, READ_FLAGS))
        return -1;
    uint8_t m0[0x80] __attribute__((aligned(16))), m1[0x80] __attribute__((aligned(16)));
    uint8_t out[0x100] __attribute__((aligned(16)));
    sweep_matrices(m0, m1, cam_m, from, to);
    memset(out, 0, sizeof out);
    typedef int(__cdecl * sweep_fn)(void *out, void *obj, void *m_from, void *m_to);
    int hit = ((sweep_fn)ADDR_SWEEP)(out, (void *)cam, m0, m1);
    g_sweep_calls++;
    if (hit != 1)
        return 0;
    float r;
    memcpy(&r, out + 8, sizeof r);
    if (!(r >= 0.0f && r <= 1.0f))
        return 0;
    *t = r;
    g_sweep_hits++;
    memcpy(g_sweep_last, out, sizeof g_sweep_last);
    return 1;
}

/* The camera's collision sphere: its own sector's walls, and (SweepEdSector) those of Ed's sector too.
   Some walls let the camera's sphere through at every height while Ed's collides with them (seen 2026-12-04:
   the camera sphere clear from 1 below to 2 above the look point, Ed's hitting the same wall even at floor
   height), so (EdCollision) Ed's own sphere is swept along the same line as well: his matrix lowered by
   EdSphereHeight, so the sphere's centre follows the line. It reports only surfaces it moves into, not ones it
   starts touching and moves away from or along (checked the same day), so Ed standing at a wall beside the
   line does not pull the camera in. Nearest hit wins. */
static int camera_sweep(uintptr_t cam, uintptr_t cam_m, const double from[3], const double to[3], double *t)
{
    double t1 = 1.0;
    int r = object_sweep(cam, cam_m, from, to, &t1);
    if (r < 0)
        return r;
    int best = r == 1;
    double tb = r == 1 ? t1 : 1.0;
    int ok = 1;
    uintptr_t ed = rd32(ADDR_PLAYER, &ok);
    if (!ok || !ed)
        ed = 0;
    if (cfg.sweep_ed_sector && ed) {
        uintptr_t sec = object_sector(ed);
        double t2 = 1.0;
        if (sec && sec != object_sector(cam) && sector_sweep(sec, cam, cam_m, from, to, &t2) == 1 && t2 < tb) {
            if (!best)
                g_sweep_hits++;
            best = 1;
            tb = t2;
            g_ed_sector_hits++;
        }
    }
    if (cfg.ed_collision && ed) {
        uintptr_t ed_m = rd32(ed + 0x24, &ok);
        double a[3] = {from[0], from[1], from[2] - cfg.ed_sphere_height};
        double b[3] = {to[0], to[1], to[2] - cfg.ed_sphere_height};
        double t3 = 1.0;
        if (ok && object_sweep(ed, ed_m, a, b, &t3) == 1 && t3 < tb) {
            if (!best)
                g_sweep_hits++;
            best = 1;
            tb = t3;
            g_ed_sphere_hits++;
        }
    }
    if (best)
        *t = tb;
    return best;
}

/* Research aid (CollisionDiagnoseKey): one log entry about the line from the pivot to the full-distance camera,
   swept several ways, to tell why a wall is missed: the camera's sphere both ways (one-sided surfaces, or a start
   inside a surface), and Ed's sphere (a different object, so a different sector and collide list). */
static void diag_line(const char *what, int r, double t, double len, int detail)
{
    if (r < 0) {
        tlog("    %s: not available", what);
    } else if (r == 0) {
        tlog("    %s: clear", what);
    } else if (!detail) {
        tlog("    %s: HIT at %.2f of the way (%.2f units)", what, t, t * len);
    } else {
        float nrm[3], pt[3];
        memcpy(nrm, g_sweep_last + 0x0C, sizeof nrm);
        memcpy(pt, g_sweep_last + 0x18, sizeof pt);
        tlog("    %s: HIT at %.2f of the way (%.2f units; kind %lu, normal %.2f %.2f %.2f, point %.2f %.2f %.2f)", what,
             t, t * len, *(DWORD *)g_sweep_last, nrm[0], nrm[1], nrm[2], pt[0], pt[1], pt[2]);
    }
}

static void collision_diagnose(uintptr_t cam, uintptr_t cam_m, const double piv[3], const double C0[3],
                               const double P[3])
{
    double len = sqrt((C0[0] - piv[0]) * (C0[0] - piv[0]) + (C0[1] - piv[1]) * (C0[1] - piv[1]) +
                      (C0[2] - piv[2]) * (C0[2] - piv[2]));
    tlog("collision diagnosis: look point %.2f %.2f %.2f, camera wanted at %.2f %.2f %.2f, drawn distance %.2f, "
         "game camera at %.2f %.2f %.2f",
         piv[0], piv[1], piv[2], C0[0], C0[1], C0[2], S->dist_cur, P[0], P[1], P[2]);
    double t = 1.0;
    int r = camera_sweep(cam, cam_m, piv, C0, &t);
    diag_line("camera sphere, look point -> camera (both sectors)", r, t, len, 0);
    t = 1.0;
    r = camera_sweep(cam, cam_m, C0, piv, &t);
    diag_line("camera sphere, camera -> look point (both sectors)", r, t, len, 0);
    int ok = 1;
    uintptr_t ed = rd32(ADDR_PLAYER, &ok);
    uintptr_t ed_m = ok ? rd32(ed + 0x24, &ok) : 0;
    if (ok && ed) {
        uintptr_t es = object_sector(ed), cs = object_sector(cam);
        tlog("    sectors: Ed %08lX, game camera %08lX%s", (unsigned long)es, (unsigned long)cs,
             es == cs ? " (same)" : "");
        t = 1.0;
        r = sector_sweep(es, cam, cam_m, piv, C0, &t);
        diag_line("camera sphere in Ed's sector only, look point -> camera", r, t, len, 0);
        /* the same line moved up and down: is the wall there only at some heights? */
        static const double DZ[] = {-1.0, -0.5, 0.5, 1.0, 1.5, 2.0};
        for (unsigned i = 0; i < sizeof DZ / sizeof DZ[0]; i++) {
            double a[3] = {piv[0], piv[1], piv[2] + DZ[i]}, b[3] = {C0[0], C0[1], C0[2] + DZ[i]};
            char what[80];
            t = 1.0;
            r = camera_sweep(cam, cam_m, a, b, &t);
            snprintf(what, sizeof what, "camera sphere, line moved %+.1f up", DZ[i]);
            diag_line(what, r, t, len, 0);
        }
        /* Ed's own spheres sit above his matrix: the same line with Ed's matrix lowered so they start at the
           look point's height */
        for (int k = 0; k < 2; k++) {
            double dz = k ? -1.3 : -0.65;
            double a[3] = {piv[0], piv[1], piv[2] + dz}, b[3] = {C0[0], C0[1], C0[2] + dz};
            char what[80];
            t = 1.0;
            r = object_sweep(ed, ed_m, a, b, &t);
            snprintf(what, sizeof what, "Ed's sphere, line moved %+.2f up", dz);
            diag_line(what, r, t, len, 1);
        }
        /* Ed's sphere starts touching a wall he stands at: does a sweep moving away from it (and along it) still
           report the wall? If not, Ed's sphere can stand in for the camera's at walls the camera ignores. */
        {
            double a[3] = {piv[0], piv[1], piv[2] - 1.3};
            double d[3] = {C0[0] - piv[0], C0[1] - piv[1], C0[2] - piv[2]};
            double away[3] = {a[0] - d[0], a[1] - d[1], a[2] + d[2]};
            double side[3] = {a[0] - d[1], a[1] + d[0], a[2]};
            double side2[3] = {a[0] + d[1], a[1] - d[0], a[2]};
            t = 1.0;
            r = object_sweep(ed, ed_m, a, away, &t);
            diag_line("Ed's sphere at the look point's height, mirrored line (away from the camera)", r, t, len, 1);
            t = 1.0;
            r = object_sweep(ed, ed_m, a, side, &t);
            diag_line("Ed's sphere at the look point's height, sideways left", r, t, len, 1);
            t = 1.0;
            r = object_sweep(ed, ed_m, a, side2, &t);
            diag_line("Ed's sphere at the look point's height, sideways right", r, t, len, 1);
        }
        t = 1.0;
        r = object_sweep(ed, ed_m, piv, C0, &t);
        diag_line("Ed's sphere, look point -> camera", r, t, len, 1);
    } else {
        tlog("    Ed's sphere: Ed not found");
    }
}

/* Aim height for the direct camera's pivot. The game's settings give 1.35 in play, but 0 while a dialogue box
   is open: the pivot then sat at Ed's feet, so the collision sweep started half inside the floor and missed the
   floor and the walls (the sweep ignores surfaces it starts inside). Below 0.5 the last good value is used. */
#define AIM_HEIGHT_DEFAULT 1.35
static double g_aim_good = AIM_HEIGHT_DEFAULT;
static double g_prev_T[3]; /* last frame's aim point on Ed (not kept across reloads) */
static int g_prev_T_ok;
static double g_dist_hold; /* seconds left before the camera may ease back out from a wall */
static int g_aim_low_logged;
static double direct_aim_height(uintptr_t set1)
{
    double h = rdf(set1 + SET_AIM_HEIGHT);
    if (h >= 0.5 && h < 10.0) {
        g_aim_good = h;
        g_aim_low_logged = 0;
        return h;
    }
    if (!g_aim_low_logged) {
        g_aim_low_logged = 1;
        tlog("  direct camera: game aim height %.2f (dialogue?), keeping %.2f", h, g_aim_good);
    }
    return g_aim_good;
}

/* How far the line of sight from the pivot is open at height angle 'climb' above the current one
   (units, up to CameraDistance), or -1 if the sweep is not available. */
static double climb_open(uintptr_t cam, uintptr_t cam_m, double climb)
{
    double X[3], Y[3], Z[3], C[3], t = 1.0;
    direct_pose(X, Y, Z, C, cfg.cam_distance, climb);
    int hit = camera_sweep(cam, cam_m, S->piv, C, &t);
    if (hit < 0)
        return -1.0;
    return hit ? t * cfg.cam_distance : cfg.cam_distance;
}

/* The climb for a blocked line of sight: the nearest height angle step, up first, whose line is open for
   ClimbBlockDistance, within ClimbMin/MaxDeg and PitchMin/MaxDeg. 0 = none found (the pull-in handles it). */
static double climb_search(uintptr_t cam, uintptr_t cam_m)
{
    double e0 = direct_elevation(), step = cfg.climb_step_deg * DEG;
    double lo = (cfg.climb_min_deg > cfg.pitch_min_deg ? cfg.climb_min_deg : cfg.pitch_min_deg) * DEG;
    double hi = (cfg.climb_max_deg < cfg.pitch_max_deg ? cfg.climb_max_deg : cfg.pitch_max_deg) * DEG;
    for (int k = 1; k <= 16; k++) {
        int tried = 0;
        for (int dir = 1; dir >= -1; dir -= 2) {
            double c = dir * k * step;
            if (e0 + c > hi || e0 + c < lo)
                continue;
            tried = 1;
            if (climb_open(cam, cam_m, c) >= cfg.climb_block)
                return c;
        }
        if (!tried)
            break;
    }
    return 0.0;
}

/* Direct camera: build the whole gameplay view from the mouse and Ed's position.
   E = Ed's position, P = the game camera's position (only used to notice walls). */
static void build_direct_view(uint8_t *view, uintptr_t set1, uintptr_t cam_m, uintptr_t actor, const double E[3],
                              const double P[3])
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = S->render_qpc.QuadPart && g_qpf.QuadPart
                    ? (double)(now.QuadPart - S->render_qpc.QuadPart) / g_qpf.QuadPart
                    : 0.0;
    S->render_qpc = now;

    /* pivot: the point the camera looks at, following Ed through a light spring */
    double T[3] = {E[0], E[1], E[2] + direct_aim_height(set1)};
    int snap = !S->have_piv || dt <= 0.0 || dt > 0.2;
    if (!snap) {
        double dx = S->piv[0] - T[0], dy = S->piv[1] - T[1], dz = S->piv[2] - T[2];
        if (dx * dx + dy * dy + dz * dz > 25.0)
            snap = 1; /* teleport, respawn, long pause */
    }
    if (snap) {
        for (int i = 0; i < 3; i++) {
            S->piv[i] = T[i];
            S->piv_vel[i] = 0.0;
        }
        S->have_piv = 1;
        g_view_yaw = g_world;
    } else {
        S->piv[0] = smooth_damp(S->piv[0], T[0], &S->piv_vel[0], cfg.follow_xy_s, dt);
        S->piv[1] = smooth_damp(S->piv[1], T[1], &S->piv_vel[1], cfg.follow_xy_s, dt);
        S->piv[2] = smooth_damp(S->piv[2], T[2], &S->piv_vel[2], cfg.follow_z_s, dt);
        /* On a lift or moving platform Ed moves steadily, so the spring trailed him by speed x smoothing time
           (over a unit on lifts): the view sagged below him, the collision sweep started inside the lift and
           the camera snapped in and out. The trail is capped; at the cap the pivot moves with Ed. */
        if (cfg.follow_max_lag > 0.0) {
            for (int i = 0; i < 3; i++) {
                double lag = S->piv[i] - T[i];
                if (fabs(lag) > cfg.follow_max_lag) {
                    S->piv[i] = T[i] + (lag > 0 ? cfg.follow_max_lag : -cfg.follow_max_lag);
                    if (g_prev_T_ok)
                        S->piv_vel[i] = (T[i] - g_prev_T[i]) / dt; /* Ed's own speed: no overshoot at the stop */
                }
            }
        }
        /* yaw: mouse steps were already added in on_mouse_frame; what is left (Camera Angle key,
           swing back behind Ed, the game's own camera moves) glides with a 0.15 s time constant, at most
           GlideMaxDegPerSec fast (the game's swings jumped up to 45 degrees at a time on lifts) */
        double r = wrap_pi(g_world - g_view_yaw);
        double stp = r * (1.0 - exp(-dt / 0.15));
        double cap = cfg.glide_max_dps * DEG * dt;
        if (cfg.glide_max_dps > 0.0 && fabs(stp) > cap)
            stp = stp > 0 ? cap : -cap;
        g_view_yaw = wrap_pi(g_view_yaw + stp);
    }
    for (int i = 0; i < 3; i++)
        g_prev_T[i] = T[i];
    g_prev_T_ok = 1;

    /* distance: fixed; pulled in at once when the game's own camera is held close by a wall
       (well inside its own wanted distance at +0x30), eased back out afterwards */
    double want = cfg.cam_distance;
    double X0[3], Y0[3], Z0[3], C0[3];
    direct_pose(X0, Y0, Z0, C0, cfg.cam_distance, 0.0);
    /* Ed running towards the camera: the game then swings its own camera round to get behind him,
       through or past him, so its distance says nothing about walls. Measured from the pivot's
       velocity along our line of sight; held 0.5 s after, while the game's swing settles. */
    {
        double hy = sqrt(Y0[0] * Y0[0] + Y0[1] * Y0[1]);
        double toward = hy > 1e-3 ? (S->piv_vel[0] * Y0[0] + S->piv_vel[1] * Y0[1]) / hy : 0.0;
        double speed = sqrt(S->piv_vel[0] * S->piv_vel[0] + S->piv_vel[1] * S->piv_vel[1]);
        if (toward > cfg.approach_speed && toward > 0.5 * speed)
            g_approach_tick = GetTickCount();
    }
    int approaching = g_approach_tick && GetTickCount() - g_approach_tick < 500;
    int swept = -1;
    double base_open = cfg.cam_distance; /* how far the line of sight is open at the mouse's height angle */
    uintptr_t sweep_cam = 0;
    if (cfg.camera_collision) {
        /* modern 'spring arm': sweep the game camera's own collision sphere from the point the camera looks
           at out to where the camera should be; stop it where it first touches something */
        int ok = 1;
        uintptr_t cam = rd32(rd32(ADDR_CAM_SLOTS, &ok), &ok);
        double t = 1.0;
        swept = ok ? camera_sweep(cam, cam_m, S->piv, C0, &t) : -1;
        sweep_cam = cam;
        if (swept == 1) {
            want = t * cfg.cam_distance;
            base_open = want;
            S->coll_frames++;
            if (t < g_sweep_tmin)
                g_sweep_tmin = t;
            if (g_sweep_log_n < 2 && GetTickCount() - g_sweep_log_tick >= 1000) {
                g_sweep_log_tick = GetTickCount();
                g_sweep_log_n++;
                float nrm[3], pt[3];
                memcpy(nrm, g_sweep_last + 0x0C, sizeof nrm);
                memcpy(pt, g_sweep_last + 0x18, sizeof pt);
                tlog("  camera collision: hit at %.2f of the way -> distance %.2f (kind %lu, object %08lX, normal %.2f %.2f %.2f, "
                     "point %.2f %.2f %.2f; look point %.2f %.2f %.2f)",
                     t, want, *(DWORD *)g_sweep_last, *(DWORD *)(g_sweep_last + 0x6C), nrm[0], nrm[1], nrm[2], pt[0],
                     pt[1], pt[2], S->piv[0], S->piv[1], S->piv[2]);
            }
        }
    }
    if (cfg.diag_vk) {
        static int diag_prev;
        int down = (GetAsyncKeyState(cfg.diag_vk) & 0x8000) != 0;
        if (down && !diag_prev) {
            int ok = 1;
            uintptr_t cam = rd32(rd32(ADDR_CAM_SLOTS, &ok), &ok);
            if (ok)
                collision_diagnose(cam, cam_m, S->piv, C0, P);
        }
        diag_prev = down;
    }
    if (cfg.game_collision && swept < 0) {
        double gd = sqrt((P[0] - T[0]) * (P[0] - T[0]) + (P[1] - T[1]) * (P[1] - T[1]) +
                         (P[2] - T[2]) * (P[2] - T[2]));
        double gwant = rdf(set1 + 0x30);
        if (gwant > 0.5 && gd < 0.6 * gwant && gd < want) {
            /* A wall pushes the game camera in along the line from the point it looks at to the camera
               you see (it starts each frame from our synced pose). When Ed runs towards the camera the
               game instead swings its camera round to get behind him, passing close to him off that
               line: not a wall. Accept the pull-in only when the game camera is near our line of sight. */
            double along = (P[0] - T[0]) * Y0[0] + (P[1] - T[1]) * Y0[1] + (P[2] - T[2]) * Y0[2];
            double c = gd > 1e-3 ? along / gd : 1.0;
            double off_deg = acos(c > 1.0 ? 1.0 : c < -1.0 ? -1.0 : c) / DEG;
            int accept = off_deg <= cfg.coll_max_angle_deg && !approaching;
            if (accept) {
                want = gd;
                S->coll_frames++;
            } else {
                g_coll_rejected++;
            }
            if (g_coll_log_n < 50 && GetTickCount() - g_coll_log_tick >= 100) {
                g_coll_log_tick = GetTickCount();
                g_coll_log_n++;
                tlog("  wall check: game camera %.2f from the look point (wants %.2f), %.0f deg off our line "
                     "of sight%s -> %s",
                     gd, gwant, off_deg, approaching ? ", Ed running at the camera" : "", accept ? "pull in" : "ignored");
            }
        }
    }
    /* Climb: a wall close behind Ed (the line of sight open for less than ClimbBlockDistance) would put the
       camera in him; move to the nearest open height angle instead, eased in and back out. Released once the
       line at the mouse's own height is open again with some room to spare (no flicker at the edge). */
    if (cfg.climb && swept >= 0) {
        double prev = g_climb_target;
        if (base_open < cfg.climb_block) {
            g_climb_target = climb_search(sweep_cam, cam_m);
            if (g_climb_target == 0.0)
                g_climb_none++;
        } else if (base_open >= cfg.climb_block + 0.4) {
            g_climb_target = 0.0;
        }
        if (prev == 0.0 && g_climb_target != 0.0) {
            g_climb_starts++;
            if (g_climb_starts <= 3)
                tlog("  climb: line of sight open only %.2f -> height angle %+.1f deg", base_open,
                     g_climb_target / DEG);
        }
    } else {
        g_climb_target = 0.0;
    }
    if (snap) {
        g_climb = g_climb_target;
    } else {
        double tau = fabs(g_climb_target) > fabs(g_climb) ? cfg.climb_in_s : cfg.climb_out_s;
        g_climb += (g_climb_target - g_climb) * (tau > 1e-4 ? 1.0 - exp(-dt / tau) : 1.0);
        if (g_climb_target == 0.0 && fabs(g_climb) < 0.001)
            g_climb = 0.0;
    }
    if (g_climb != 0.0) {
        g_climb_frames++;
        /* the distance comes from the line actually drawn */
        double open = climb_open(sweep_cam, cam_m, g_climb);
        if (open >= 0.0)
            want = open;
    }
    if (want < 0.5)
        want = 0.5;
    /* In at once (never through a wall), out slowly and only after DistanceHoldSeconds without a closer hit:
       moving past bars, gaps and ledges (a lift shaft) pumped the camera in and out several times a second. */
    if (snap || want <= S->dist_cur) {
        if (!snap && want < S->dist_cur - 0.05)
            g_dist_hold = cfg.dist_hold_s;
        S->dist_cur = want;
    } else if (g_dist_hold > 0.0) {
        g_dist_hold -= dt;
    } else {
        S->dist_cur += (want - S->dist_cur) * (1.0 - exp(-dt / cfg.dist_return_s));
    }

    double X[3], Y[3], Z[3], C[3];
    direct_pose(X, Y, Z, C, S->dist_cur, g_climb);

    float vpos[3], vrot[9];
    view_from_axes(X, Y, Z, C, vpos, vrot);
    memcpy(view + 0x04, vpos, sizeof vpos);
    memcpy(view + 0x10, vrot, sizeof vrot);
    memcpy(view + 0x34, vrot, sizeof vrot);
    S->direct_frames++;

    /* Sync: this runs while the game draws, after its camera update for this frame. Putting our pose
       into the camera object's world matrix means the game's camera update starts from the camera
       you see. (on_mouse_frame syncs again at the start of the next frame, with that frame's mouse.) */
    /* At the full distance, not the pulled-in one: the game moves its camera back out only slowly
       (~0.6 units/s), so handing it a pulled-in pose kept it close, which read as a wall again next
       frame and held the view near Ed for seconds. Same direction, so Ed's controls are unchanged. */
    if (cfg.sync_game_camera && write_game_camera(cam_m, actor, X0, Y0, Z0, C0))
        S->sync_frames++;
}

static void apply_tilt(uint8_t *view)
{
    if (!g_enabled_rt || S->in_cine)
        return;

    int ok = 1;
    uintptr_t table = rd32(ADDR_CAM_SLOTS, &ok);
    uintptr_t cam = rd32(table, &ok);
    uintptr_t actor = rd32(cam + 0x04, &ok);
    uintptr_t data = rd32(actor + 0x10, &ok);
    uintptr_t set1 = rd32(data + 0x04, &ok);
    uintptr_t target = cam_focus(rd32(data + 0x10, &ok));
    uintptr_t cam_m = rd32(cam + 0x24, &ok);
    uintptr_t tgt_m = rd32(target + 0x24, &ok);
    if (!ok || !mem_ok(cam_m, 0x58, READ_FLAGS) || !mem_ok(tgt_m + 4, 12, READ_FLAGS) ||
        !mem_ok(set1 + SET_LOOK_FLAG, SET_AIM_HEIGHT + 8 - SET_LOOK_FLAG, READ_FLAGS))
        return;
    if (rdf(set1 + SET_LOOK_FLAG) != 0.0f) {
        apply_look_view(view, cam_m, tgt_m); /* Look mode: only the mouse pitch, if any */
        return;
    }

    const volatile float *w = (const volatile float *)(cam_m + 4);
    double P[3] = {w[0], w[1], w[2]};
    double X[3] = {w[3], w[4], w[5]};
    double Y[3] = {w[6], w[7], w[8]};
    double Z[3] = {w[9], w[10], w[11]};

    /* the game's own elevation: Y is the unit vector from the aim point to the camera */
    double e0 = asin(Y[2] > 1.0 ? 1.0 : Y[2] < -1.0 ? -1.0 : Y[2]);
    int direct = cfg.direct_camera && g_active;
    g_tilt_e0 = direct ? cfg.base_pitch_deg * DEG : e0; /* the mouse tilt limits are relative to this */

    /* Instant turn: how far the game camera's actual angle around Ed is behind the mouse angle */
    double E[3] = {rdf(tgt_m + 4), rdf(tgt_m + 8), rdf(tgt_m + 12)};
    double dyaw = 0.0;
    /* Not with the direct camera: it draws the view from g_world itself, and the game camera keeps its own
       position (only its direction is synced), so the gap below is a fixed offset, not a stuck camera.
       Re-syncing to it swung the view round Ed every 2 s while the mouse was idle. */
    if (!direct && cfg.instant_turn && g_active && hypot(P[0] - E[0], P[1] - E[1]) > 0.3) {
        double diff = wrap_pi(g_world - atan2(P[1] - E[1], P[0] - E[0]));
        if (!g_yaw_sync && fabs(diff) < 2.0 * DEG)
            g_yaw_sync = 1; /* the game camera has caught up after a Camera Angle key glide */
        if (g_yaw_sync) {
            /* Any gap is fine while the game camera is still gliding after the mouse: the view is a
               rotation, so even a gap past 180 degrees draws the right picture. Only if the game
               camera stops following (mouse idle 0.3 s, gap over 30 degrees and not shrinking for
               1.5 s, e.g. a scripted camera zone holding the angle) does the mouse adopt the game's
               angle, so the picture never stays detached from the real camera. */
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            double dt = g_prev_view_qpc.QuadPart && g_qpf.QuadPart
                            ? (double)(now.QuadPart - g_prev_view_qpc.QuadPart) / g_qpf.QuadPart
                            : 0.0;
            g_prev_view_qpc = now;
            if (dt < 0.0 || dt > 0.25)
                dt = 0.0;
            double gap = fabs(diff);
            int idle = GetTickCount() - g_last_dx_tick > 300;
            if (idle && gap > 30.0 * DEG && dt > 0.0 && (g_prev_gap - gap) / dt < 5.0 * DEG)
                g_stuck_s += dt;
            else
                g_stuck_s = 0.0;
            g_prev_gap = gap;
            if (g_stuck_s > 1.5) {
                tlog("game camera stopped following the mouse (gap %.0f deg); mouse angle re-synced to it",
                     diff / DEG);
                g_world = wrap_pi(g_world - diff);
                g_omega = 0.0;
                g_stuck_s = 0.0;
            } else {
                dyaw = diff;
            }
        }
    }
    if (!direct && fabs(g_tilt) < 1e-6 && fabs(dyaw) < 1e-6)
        return;

    /* Only touch a view that is exactly the gameplay camera's: rebuild it from W and compare. */
    if (!view_matches(view, X, Y, Z, P)) {
        g_tilt_skips++;
        return;
    }
    float vpos[3], vrot[9];

    if (direct) {
        build_direct_view(view, set1, cam_m, actor, E, P);
        g_tilt_frames++;
        return;
    }

    /* distance from the camera back along its view ray to the aim point (Ed + aim height) */
    double A[3] = {E[0], E[1], E[2] + rdf(set1 + SET_AIM_HEIGHT)};
    double d = (P[0] - A[0]) * Y[0] + (P[1] - A[1]) * Y[1] + (P[2] - A[2]) * Y[2];
    if (!(d > 0.3 && d < 60.0)) {
        g_tilt_skips++;
        return;
    }

    /* instant turn: rotate the whole camera about the vertical axis through Ed by dyaw
       (d is unchanged by this, since the aim point is on that axis) */
    if (dyaw != 0.0) {
        double c = cos(dyaw), s = sin(dyaw);
        double *v[3] = {X, Y, Z};
        for (int k = 0; k < 3; k++) {
            double x = v[k][0], y = v[k][1];
            v[k][0] = x * c - y * s;
            v[k][1] = x * s + y * c;
        }
        double rx = P[0] - A[0], ry = P[1] - A[1];
        P[0] = A[0] + rx * c - ry * s;
        P[1] = A[1] + rx * s + ry * c;
        if (fabs(dyaw) > g_yaw_max)
            g_yaw_max = fabs(dyaw);
    }

    /* clamp the tilted elevation into [PitchMin, PitchMax], widened to include the game's own */
    double lo = cfg.pitch_min_deg * DEG, hi = cfg.pitch_max_deg * DEG;
    if (e0 < lo)
        lo = e0;
    if (e0 > hi)
        hi = e0;
    double e = e0 + g_tilt;
    e = e < lo ? lo : e > hi ? hi : e;
    double delta = e - e0, c = cos(delta), s = sin(delta);

    /* orbit about the camera's side axis X through the point on the view ray at distance d:
       Y' = Y cos + Z sin, Z' = Z cos - Y sin (X x Y = Z), P' = pivot + Y' d */
    double Y2[3], Z2[3], P2[3];
    for (int i = 0; i < 3; i++) {
        double pivot = P[i] - Y[i] * d;
        Y2[i] = Y[i] * c + Z[i] * s;
        Z2[i] = Z[i] * c - Y[i] * s;
        P2[i] = pivot + Y2[i] * d;
    }
    view_from_axes(X, Y2, Z2, P2, vpos, vrot);
    memcpy(view + 0x04, vpos, sizeof vpos);
    memcpy(view + 0x10, vrot, sizeof vrot);
    memcpy(view + 0x34, vrot, sizeof vrot);
    g_tilt_frames++;
}

/* ------------------------------------------------------------------ */
/* Research aid (TraceCameraWrites=1, off by default): for 3 seconds, note which game code writes the   */
/* game camera's position, using the CPU's debug registers on the game thread (watch only: nothing in   */
/* the game is changed). Logs each writing instruction with the calls on its stack, then switches off.  */
/* ------------------------------------------------------------------ */
#define TRACE_MAX 24
#define TRACE_STACK 128
#define CODE_LO 0x401000u
#define CODE_HI 0x4D10B4u
struct trace_hit {
    DWORD eip, dr, count;
    DWORD stack[TRACE_STACK];
};
static struct trace_hit g_tr[TRACE_MAX];
static volatile LONG g_tr_n, g_tr_total, g_tr_on, g_tr_done;
static PVOID g_tr_veh;
static DWORD g_tr_tid, g_tr_t0;

static LONG CALLBACK trace_veh(EXCEPTION_POINTERS *ep)
{
    if (!g_tr_on || ep->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP)
        return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT *c = ep->ContextRecord;
    DWORD hit = c->Dr6 & 0xF;
    if (!hit)
        return EXCEPTION_CONTINUE_SEARCH;
    c->Dr6 = 0;
    InterlockedIncrement(&g_tr_total);
    DWORD dr = (hit & 1) ? 0 : (hit & 2) ? 1 : (hit & 4) ? 2 : 3;
    LONG n = g_tr_n;
    for (LONG i = 0; i < n; i++)
        if (g_tr[i].eip == c->Eip && g_tr[i].dr == dr) {
            g_tr[i].count++;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    if (n < TRACE_MAX) {
        g_tr[n].eip = c->Eip;
        g_tr[n].dr = dr;
        g_tr[n].count = 1;
        if (mem_ok(c->Esp, sizeof g_tr[n].stack, READ_FLAGS))
            memcpy(g_tr[n].stack, (void *)(uintptr_t)c->Esp, sizeof g_tr[n].stack);
        g_tr_n = n + 1;
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

struct dr_job {
    DWORD tid, a[3];
    int on;
};
static DWORD WINAPI dr_apply(LPVOID p)
{
    struct dr_job *j = (struct dr_job *)p;
    HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, j->tid);
    if (!t)
        return 1;
    DWORD r = 2;
    if (SuspendThread(t) != (DWORD)-1) {
        CONTEXT c;
        memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (GetThreadContext(t, &c)) {
            c.Dr0 = j->on ? j->a[0] : 0;
            c.Dr1 = j->on ? j->a[1] : 0;
            c.Dr2 = j->on ? j->a[2] : 0;
            c.Dr3 = 0;
            DWORD dr7 = 0;
            for (int i = 0; j->on && i < 3; i++)
                if (j->a[i]) /* local enable; RW=01 (writes), LEN=11 (4 bytes) */
                    dr7 |= (1u << (i * 2)) | (0xDu << (16 + i * 4));
            c.Dr7 = dr7;
            c.Dr6 = 0;
            r = SetThreadContext(t, &c) ? 0 : 3;
        }
        ResumeThread(t);
    }
    CloseHandle(t);
    return r;
}
/* the debug registers of a thread can't be set from that thread itself: use a helper thread then */
static int set_watch(DWORD tid, const DWORD a[3], int on)
{
    struct dr_job j = {tid, {a ? a[0] : 0, a ? a[1] : 0, a ? a[2] : 0}, on};
    if (GetCurrentThreadId() != tid)
        return dr_apply(&j) == 0;
    HANDLE h = CreateThread(NULL, 0, dr_apply, &j, 0, NULL);
    if (!h)
        return 0;
    DWORD code = 9;
    WaitForSingleObject(h, 3000);
    GetExitCodeThread(h, &code);
    CloseHandle(h);
    return code == 0;
}

static int looks_like_return(DWORD v)
{
    if (v < CODE_LO + 8 || v >= CODE_HI)
        return 0;
    const uint8_t *b = (const uint8_t *)(uintptr_t)v;
    return b[-5] == 0xE8 || (b[-6] == 0xFF && (b[-5] & 0x38) == 0x10) ||
           (b[-3] == 0xFF && (b[-2] & 0x38) == 0x10) || (b[-2] == 0xFF && (b[-1] & 0x38) == 0x10);
}

static void trace_frame(void)
{
    if (!cfg.trace_cam_writes || g_tr_done)
        return;
    if (!g_tr_on) {
        int ok = 1;
        uintptr_t cam = rd32(rd32(ADDR_CAM_SLOTS, &ok), &ok);
        uintptr_t actor = rd32(cam + 4, &ok), cam_m = rd32(cam + 0x24, &ok), loc = rd32(cam + 0x20, &ok);
        uintptr_t mech = rd32(actor + 0x14, &ok);
        if (!ok || !loc || !cam_m || !mech)
            return;
        DWORD a[3] = {(DWORD)(loc + 4), (DWORD)(mech + MECH_CAM_POS), (DWORD)(cam_m + 4)};
        g_tr_veh = AddVectoredExceptionHandler(1, trace_veh);
        g_tr_tid = GetCurrentThreadId();
        g_tr_on = 1;
        g_tr_t0 = GetTickCount();
        if (!g_tr_veh || !set_watch(g_tr_tid, a, 1)) {
            g_tr_on = 0;
            g_tr_done = 1;
            tlog("trace: could not set the write watch");
            return;
        }
        tlog("trace: watching writes to local matrix pos %08lX, mech+0x12C %08lX, global matrix pos %08lX "
             "on thread %lu for 3 s", a[0], a[1], a[2], g_tr_tid);
        return;
    }
    if (GetTickCount() - g_tr_t0 < 3000)
        return;
    set_watch(g_tr_tid, NULL, 0);
    g_tr_on = 0;
    g_tr_done = 1;
    static const char *what[] = {"local matrix pos", "mech+0x12C", "global matrix pos", "?"};
    tlog("trace: %ld writes seen, %ld places", g_tr_total, g_tr_n);
    for (LONG i = 0; i < g_tr_n; i++) {
        char line[600];
        int len = wsprintfA(line, "trace: %s written before %08lX x%lu; returns on stack:", what[g_tr[i].dr],
                            g_tr[i].eip, g_tr[i].count);
        int shown = 0;
        for (int k = 0; k < TRACE_STACK && shown < 14 && len < 560; k++)
            if (looks_like_return(g_tr[i].stack[k])) {
                len += wsprintfA(line + len, " +%X:%08lX", k * 4, g_tr[i].stack[k]);
                shown++;
            }
        tlog("%s", line);
    }
}

static void trace_stop(void)
{
    if (g_tr_on) {
        set_watch(g_tr_tid, NULL, 0);
        g_tr_on = 0;
    }
    if (g_tr_veh) {
        RemoveVectoredExceptionHandler(g_tr_veh);
        g_tr_veh = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* the module                                                           */
/* ------------------------------------------------------------------ */

static int camera_init(void *state)
{
    load_config();
    S = (struct camera_state *)state;
    if (S->magic != STATE_MAGIC || S->size != sizeof *S) {
        memset(S, 0, sizeof *S);
        S->magic = STATE_MAGIC;
        S->size = sizeof *S;
        g_enabled_rt = 1;
        g_tilt_e0 = 25.8 * DEG;
        tlog("camera: fresh state");
    } else {
        tlog("camera: state kept (world angle %.1f deg, tilt %+.1f deg, enabled %d)", g_world / DEG, g_tilt / DEG,
             g_enabled_rt);
    }
    tlog("camera settings: Sensitivity %.3f, InvertX %d, ToggleKey 0x%02X, BehindAngle %.1f, LeadSeconds %.2f, "
         "BlockGameMouse %d, InstantTurn %d, ReturnDelay %.1fs, TiltSensitivity %.3f, InvertY %d, pitch %.0f..%.0f deg",
         cfg.sens_deg, cfg.invert_x, cfg.toggle_vk, cfg.behind_deg, cfg.lead_s, cfg.block_game_mouse,
         cfg.instant_turn, cfg.return_delay_s, cfg.tilt_sens_deg, cfg.invert_y, cfg.pitch_min_deg,
         cfg.pitch_max_deg);
    tlog("camera direct: DirectCamera %d, CameraDistance %.2f, DefaultPitch %.1f, FollowSmoothing %.3f/%.3fs, "
         "DistanceReturn %.2fs (hold %.2fs), FollowMaxLag %.2f, GlideMaxDegPerSec %.0f, CameraCollision %d, GameCollision %d",
         cfg.direct_camera, cfg.cam_distance, cfg.base_pitch_deg, cfg.follow_xy_s, cfg.follow_z_s,
         cfg.dist_return_s, cfg.dist_hold_s, cfg.follow_max_lag, cfg.glide_max_dps, cfg.camera_collision,
         cfg.game_collision);
    tlog("camera collision: SweepEdSector %d, EdCollision %d (sphere height %.2f)", cfg.sweep_ed_sector,
         cfg.ed_collision, cfg.ed_sphere_height);
    if (cfg.diag_vk)
        tlog("camera collision diagnosis on key %d", cfg.diag_vk);
    tlog("camera climb: Climb %d, ClimbBlockDistance %.2f, ClimbStep %.1f deg, climb %.0f..%.0f deg, in %.2fs, out %.2fs",
         cfg.climb, cfg.climb_block, cfg.climb_step_deg, cfg.climb_min_deg, cfg.climb_max_deg, cfg.climb_in_s,
         cfg.climb_out_s);
    tlog("camera cutscenes: PauseInCutscenes %d", cfg.cine_pause);
    tlog("camera look: MouseLook %d, LookSensitivity %.3f, look pitch %.0f..%.0f deg, LookSetsCamera %d, LookKeys %d",
         cfg.mouse_look, cfg.look_sens_deg, cfg.look_pitch_min_deg, cfg.look_pitch_max_deg, cfg.look_sets_camera,
         cfg.look_keys);
    return 1;
}

static void camera_shutdown(void)
{
    trace_stop();
    look_keys_on(); /* only this copy's own record: the state block may already belong to the next core */
}

static void camera_mouse(long *mouse_state, int valid)
{
    LONG dx = 0, dy = 0;
    if (valid && mouse_state) {
        dx = mouse_state[0];
        dy = mouse_state[1];
        if (cfg.block_game_mouse)
            mouse_state[0] = mouse_state[1] = 0;
    }
    on_mouse_frame(dx, dy);
    trace_frame();
}

static void camera_view(uint8_t *view) { apply_tilt(view); }

const qol_module camera_module = {
    "Camera", sizeof(struct camera_state), camera_init, camera_shutdown, camera_mouse, camera_view, NULL,
};
