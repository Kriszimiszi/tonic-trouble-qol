/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Vehicle module of the Tonic Trouble QoL mod: smooth steering of the wooden flying platform Ed steers with his
 * pogo stick.
 *
 * The game turns it in steps: each press of left / right starts a turn only about 0.55 s later, at a fixed
 * 80 deg/s, and the turn always runs on to a whole step of about 27-30 deg after the key is let go. While Ed
 * steers it, this module turns the platform itself, with Ed on it: from the first frame a key is held, easing up
 * to TurnSpeedDeg, and easing out within TurnEaseSeconds of letting go. Ed's position and heading are his own
 * (the game rebuilds his matrices from his dynamics, not from the platform), so he is turned about the
 * platform's origin with it.
 * The game's own turning: with GameAnimations=1 the game still sees the keys, so Ed plays his steering
 * animations; whatever its script turned since the last frame is taken back. With GameAnimations=0 the two
 * actions it turns on (Button_Left / Button_Right) are switched off instead (their keyword pointer set to NULL,
 * which the game evaluates as "not pressed", as the camera module's LookKeys does).
 *
 * The game's steering script also turns Ed during its own turn, through the matrix builder (0x47BEA0), and Ed is
 * drawn before the view copy; so that builder is detoured and Ed is put back right after it builds his matrix.
 * Found by experiment (docs/research/10-vehicle-research.md):
 *  - Ed rides as a child of the platform: his superobject's parent (+0x1C) is a part of it, whose parent is the
 *    platform's actor superobject. Its instance name is in its standard-game block ([[so+4]+4] + 0x48).
 *  - The platform keeps its heading (radians) in its dynamics block ([[so+4]+8]) at +0x184, with copies at
 *    +0x3A8 and +0x3C4. When the game turns it, it rebuilds the platform's matrices from that heading; otherwise
 *    it leaves the matrices alone. So this module turns both: the heading copies and the 3x3 of the local and
 *    global matrices (each held twice in the 0x58-byte matrix block, at +0x10 and +0x34).
 *  - Ed steers only in a run of his animation states (index 188-196 in his family's state list: [[Ed+4]+0] + 4
 *    is the current state, [state+8] the list header: +0 first, +8 count; states are linked by +0). Standing on
 *    the platform with the pogo out, he walks with the same keys, so the module only steps in while he steers.
 *
 * Runs inside TTQoL.dll (core/core.c). Settings: [Vehicle] in TTQoL.ini. Contains no game code.
 */
#include "module.h"

#define SECTION "Vehicle"

#define ADDR_PLAYER      0x8BD7B4u /* -> Ed's superobject */
#define SO_TYPE          0x00u
#define SO_ENGINE        0x04u
#define SO_PARENT        0x1Cu
#define SO_LOCAL         0x20u
#define SO_GLOBAL        0x24u
#define SO_TYPE_ACTOR    4u
#define ENG_3D           0x00u
#define ENG_STDGAME      0x04u
#define ENG_DYNAMICS     0x08u
#define STD_NAME         0x48u /* instance name (text) */
#define D3_STATE         0x04u /* -> current state */
#define STATE_NEXT       0x00u
#define STATE_LIST       0x08u /* -> list header: +0 first state, +8 count */
static const uint32_t HEADING_COPIES[] = {0x184u, 0x3A8u, 0x3C4u};
#define DYN_BYTES        0x3C8u
#define MATRIX_BYTES     0x58u

static struct {
    double speed;      /* rad/s */
    double ease;       /* s */
    int state_lo, state_hi;
    int game_anims;    /* the game still sees left / right: Ed's steering animations play */
    char names[256];   /* comma-separated instance-name prefixes; empty = any */
} cfg;

#define STATE_MAGIC 0x56454831u
struct vehicle_state {
    uint32_t magic, size;
};
static struct vehicle_state *S;

/* this copy of the core's: on a reload the new core starts before the old one shuts down and puts these back */
static const char *const TURN_ACTIONS[2] = {"Button_Left", "Button_Right"};
static uintptr_t g_off_action[2], g_off_kw[2];
static int g_keys_off;
static double g_rate;          /* current turn rate, rad/s, + = left */
static double g_written = NAN; /* the platform's heading after this module's last frame (NAN = none) */
static uintptr_t g_vehicle;    /* the platform being steered, 0 = none */
static LARGE_INTEGER g_qpf, g_prev;
static uintptr_t g_cache_list; /* Ed's state list the cached range belongs to */
static uintptr_t g_cache_lo[16];
static int g_cache_n;
static int g_logged_bad;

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

/* the input actions read every frame, looked up again only when the game's action table moves */
static const char *const INPUTS[6] = {"Left_Key",  "Left_Pad",  "Button_LeftAnalogic",
                                      "Right_Key", "Right_Pad", "Button_RightAnalogic"};
static uintptr_t g_input[6], g_input_table;

static int held(int i)
{
    int ok = 1;
    uintptr_t t = rd32(ADDR_ACTION_TABLE, &ok);
    if (!ok)
        return 0;
    if (t != g_input_table) {
        g_input_table = t;
        for (int j = 0; j < 6; j++)
            g_input[j] = action_by_script_name(INPUTS[j]);
    }
    uintptr_t a = g_input[i];
    return a && mem_ok(a, ACTION_STRIDE, READ_FLAGS) && *(volatile int32_t *)(a + 0x10) > 0;
}

/* Every frame while steering: an action this copy hasn't switched off yet, and that is on, is switched off. (Already
   NULL: someone else switched it off and puts it back: the camera's LookKeys, or on a reload the previous core,
   which restores it at its shutdown, one frame later; it is then taken over here.) */
static void keys_off(void)
{
    g_keys_off = 1;
    for (int i = 0; i < 2; i++) {
        if (g_off_action[i])
            continue;
        uintptr_t a = action_by_script_name(TURN_ACTIONS[i]);
        if (!a || !mem_ok(a, ACTION_STRIDE, WRITE_FLAGS) || !*(volatile uint32_t *)(a + 4))
            continue;
        g_off_action[i] = a;
        g_off_kw[i] = *(volatile uint32_t *)(a + 4);
        *(volatile uint32_t *)(a + 4) = 0;
    }
}

static void keys_on(void)
{
    if (!g_keys_off)
        return;
    g_keys_off = 0;
    for (int i = 0; i < 2; i++) {
        uintptr_t a = g_off_action[i];
        if (a && mem_ok(a, ACTION_STRIDE, WRITE_FLAGS) && *(volatile uint32_t *)(a + 4) == 0)
            *(volatile uint32_t *)(a + 4) = (uint32_t)g_off_kw[i];
        g_off_action[i] = g_off_kw[i] = 0;
    }
}

/* Is state one of Ed's steering states (index state_lo..state_hi in his family's list)? */
static int steering_state(uintptr_t state)
{
    int ok = 1;
    uintptr_t list = rd32(state + STATE_LIST, &ok);
    if (!ok || !list)
        return 0;
    if (list != g_cache_list) { /* walk the list once per family list (per level) */
        g_cache_list = list;
        g_cache_n = 0;
        uint32_t count = (uint32_t)rd32(list + 8, &ok);
        uintptr_t p = rd32(list, &ok);
        for (uint32_t i = 0; ok && p && i < count && i <= (uint32_t)cfg.state_hi; i++) {
            if ((int)i >= cfg.state_lo && g_cache_n < 16)
                g_cache_lo[g_cache_n++] = p;
            p = rd32(p + STATE_NEXT, &ok);
        }
    }
    for (int i = 0; i < g_cache_n; i++)
        if (g_cache_lo[i] == state)
            return 1;
    return 0;
}

static int name_matches(uintptr_t actor)
{
    if (!cfg.names[0])
        return 1;
    int ok = 1;
    uintptr_t std = rd32(rd32(actor + SO_ENGINE, &ok) + ENG_STDGAME, &ok);
    if (!ok || !mem_ok(std + STD_NAME, 48, READ_FLAGS))
        return 0;
    const char *name = (const char *)(std + STD_NAME);
    for (const char *p = cfg.names; *p;) {
        const char *e = strchr(p, ',');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len && strncmp(name, p, len) == 0)
            return 1;
        if (!e)
            break;
        p = e + 1;
    }
    return 0;
}

/* The platform Ed is steering, or 0. */
static uintptr_t find_vehicle(void)
{
    int ok = 1;
    uintptr_t ed = rd32(ADDR_PLAYER, &ok);
    uintptr_t state = rd32(rd32(rd32(ed + SO_ENGINE, &ok) + ENG_3D, &ok) + D3_STATE, &ok);
    if (!ok || !steering_state(state))
        return 0;
    uintptr_t so = ed;
    for (int depth = 0; depth < 3; depth++) {
        so = rd32(so + SO_PARENT, &ok);
        if (!ok || !so)
            return 0;
        if (rd32(so + SO_TYPE, &ok) == SO_TYPE_ACTOR && ok)
            return name_matches(so) ? so : 0;
    }
    return 0;
}

static void rotate_block(uintptr_t m, double c, double s)
{
    for (uint32_t base = 0x10; base <= 0x34; base += 0x24) {
        volatile float *v = (volatile float *)(m + base);
        for (int r = 0; r < 3; r++) {
            double x = v[3 * r], y = v[3 * r + 1];
            v[3 * r] = (float)(c * x - s * y);
            v[3 * r + 1] = (float)(s * x + c * y);
        }
    }
}

static uintptr_t dynamics(uintptr_t so)
{
    int ok = 1;
    uintptr_t dyn = rd32(rd32(so + SO_ENGINE, &ok) + ENG_DYNAMICS, &ok);
    return ok && mem_ok(dyn, DYN_BYTES, WRITE_FLAGS) ? dyn : 0;
}

/* The platform's heading as the game keeps it, or NAN. */
static double vehicle_heading(uintptr_t veh)
{
    uintptr_t dyn = dynamics(veh);
    return dyn ? rdf(dyn + HEADING_COPIES[0]) : NAN;
}

/* Turn the platform by delta about its own origin. */
static int turn(uintptr_t veh, double delta)
{
    int ok = 1;
    uintptr_t dyn = dynamics(veh);
    uintptr_t loc = rd32(veh + SO_LOCAL, &ok), glo = rd32(veh + SO_GLOBAL, &ok);
    if (!ok || !dyn || !mem_ok(loc, MATRIX_BYTES, WRITE_FLAGS) || !mem_ok(glo, MATRIX_BYTES, WRITE_FLAGS))
        return 0;
    double c = cos(delta), s = sin(delta);
    for (size_t i = 0; i < sizeof HEADING_COPIES / sizeof HEADING_COPIES[0]; i++)
        *(volatile float *)(dyn + HEADING_COPIES[i]) += (float)delta;
    rotate_block(loc, c, s);
    if (glo != loc)
        rotate_block(glo, c, s);
    return 1;
}

/* A matrix block (0x58 bytes: +4 position, +0x10 3x3 with a copy at +0x34). The rows are the object's axes in
   its parent's space: a point at local (x, y, z) is at position + x*row0 + y*row1 + z*row2. */
typedef struct {
    double p[3], r[3][3];
} pose;

static void pose_read(uintptr_t m, pose *o)
{
    for (int i = 0; i < 3; i++) {
        o->p[i] = rdf(m + 4 + 4 * i);
        for (int j = 0; j < 3; j++)
            o->r[i][j] = rdf(m + 0x10 + 4 * (3 * i + j));
    }
}

static void pose_write(uintptr_t m, const pose *o)
{
    for (int i = 0; i < 3; i++) {
        *(volatile float *)(m + 4 + 4 * i) = (float)o->p[i];
        for (int j = 0; j < 3; j++) {
            *(volatile float *)(m + 0x10 + 4 * (3 * i + j)) = (float)o->r[i][j];
            *(volatile float *)(m + 0x34 + 4 * (3 * i + j)) = (float)o->r[i][j];
        }
    }
}

/* out = child placed in parent (child given in parent's space) */
static void pose_mul(const pose *parent, const pose *child, pose *out)
{
    pose t;
    for (int j = 0; j < 3; j++) {
        t.p[j] = parent->p[j];
        for (int k = 0; k < 3; k++)
            t.p[j] += child->p[k] * parent->r[k][j];
        for (int i = 0; i < 3; i++) {
            t.r[i][j] = 0;
            for (int k = 0; k < 3; k++)
                t.r[i][j] += child->r[i][k] * parent->r[k][j];
        }
    }
    *out = t;
}

/* out = world pose w expressed in parent's space (parent's rows orthonormal) */
static void pose_in(const pose *parent, const pose *w, pose *out)
{
    pose t;
    for (int j = 0; j < 3; j++) {
        t.p[j] = 0;
        for (int k = 0; k < 3; k++)
            t.p[j] += (w->p[k] - parent->p[k]) * parent->r[j][k];
        for (int i = 0; i < 3; i++) {
            t.r[i][j] = 0;
            for (int k = 0; k < 3; k++)
                t.r[i][j] += w->r[i][k] * parent->r[j][k];
        }
    }
    *out = t;
}

/* Ed's place on the platform: his pose in the platform's space. His own pose is kept in his dynamics' pose records
   {x, y, z, heading} in world space (the game rebuilds his matrices from them every frame, not from the
   platform), the game's steering script turns him by its own amounts, and walls push him. So he is put back at
   this place every frame. Taken from the game until the first left / right of a steering session (he is still
   settling onto the pogo before that), then held. */
static struct {
    int locked;
    pose in_vehicle;
} g_place;

/* stats for the log: frames where the game had moved Ed off his place by the time the frame was drawn */
static struct {
    DWORD tick;
    int frames, moved;
    double worst;
} g_stat;

/* Ed's world pose at his held place; 0 if anything is unreadable */
static int held_pose(uintptr_t veh, pose *out)
{
    int ok = 1;
    uintptr_t glo = rd32(veh + SO_GLOBAL, &ok);
    if (!ok || !mem_ok(glo, MATRIX_BYTES, READ_FLAGS))
        return 0;
    pose v;
    pose_read(glo, &v);
    pose_mul(&v, &g_place.in_vehicle, out);
    return 1;
}

/* At the mouse read (start of the frame): take or hold Ed's place, in his dynamics, so the game's own update this
   frame starts from it. */
static void hold_ed(uintptr_t veh, int turning)
{
    int ok = 1;
    uintptr_t ed = rd32(ADDR_PLAYER, &ok);
    uintptr_t ed_m = rd32(ed + SO_GLOBAL, &ok), glo = rd32(veh + SO_GLOBAL, &ok);
    uintptr_t ed_dyn = ok ? dynamics(ed) : 0;
    if (!ok || !ed_dyn || !mem_ok(ed_m, MATRIX_BYTES, READ_FLAGS) || !mem_ok(glo, MATRIX_BYTES, READ_FLAGS))
        return;
    if (!g_place.locked) {
        pose v, e;
        pose_read(glo, &v);
        pose_read(ed_m, &e);
        pose_in(&v, &e, &g_place.in_vehicle);
        g_place.locked = turning;
        if (turning)
            tlog("vehicle: Ed held at %.2f, %.2f, %.2f on the platform, facing %.1f deg from it",
                 g_place.in_vehicle.p[0], g_place.in_vehicle.p[1], g_place.in_vehicle.p[2],
                 atan2(g_place.in_vehicle.r[0][1], g_place.in_vehicle.r[0][0]) * 180.0 / 3.14159265358979);
        return;
    }
    pose w;
    if (!held_pose(veh, &w))
        return;
    float h = (float)atan2(w.r[0][1], w.r[0][0]);
    for (size_t i = 0; i < sizeof HEADING_COPIES / sizeof HEADING_COPIES[0]; i++) {
        volatile float *p = (volatile float *)(ed_dyn + HEADING_COPIES[i] - 0xC);
        p[0] = (float)w.p[0];
        p[1] = (float)w.p[1];
        p[2] = (float)w.p[2];
        p[3] = h;
    }
}

/* ------------------------------------------------------------------ */
/* Research aid (TraceEdWrites=1, off by default): for 4 s after the first left / right of a steering session,
   note which code writes Ed's drawn matrix (global +0x10), his local matrix (+0x10) and his dynamics heading,
   with the CPU's debug registers on the game thread (watch only), and in which part of the frame: after the
   mouse read (1) or after the view copy (2). Logs each writing instruction with the returns on its stack. */
/* ------------------------------------------------------------------ */
#define TRACE_MAX 24
#define TRACE_STACK 96
#define CODE_LO 0x401000u
#define CODE_HI 0x4D10B4u
struct trace_hit {
    DWORD eip, dr, count, phase_mask;
    DWORD stack[TRACE_STACK];
};
static struct trace_hit g_tr[TRACE_MAX];
static volatile LONG g_tr_n, g_tr_total, g_tr_on, g_tr_done, g_phase;
static PVOID g_tr_veh;
static DWORD g_tr_tid, g_tr_t0;
static int g_trace_cfg;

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
    DWORD dr = (hit & 1) ? 0 : (hit & 2) ? 1 : 2;
    LONG n = g_tr_n;
    for (LONG i = 0; i < n; i++)
        if (g_tr[i].eip == c->Eip && g_tr[i].dr == dr) {
            g_tr[i].count++;
            g_tr[i].phase_mask |= 1u << g_phase;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    if (n < TRACE_MAX) {
        g_tr[n].eip = c->Eip;
        g_tr[n].dr = dr;
        g_tr[n].count = 1;
        g_tr[n].phase_mask = 1u << g_phase;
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
/* a thread's debug registers can't be set from that thread itself: a helper thread does it */
static int set_watch(DWORD tid, const DWORD a[3], int on)
{
    struct dr_job j = {tid, {a ? a[0] : 0, a ? a[1] : 0, a ? a[2] : 0}, on};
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
    if (!g_trace_cfg || g_tr_done || !g_place.locked)
        return;
    if (!g_tr_on) {
        int ok = 1;
        uintptr_t ed = rd32(ADDR_PLAYER, &ok);
        uintptr_t eg = rd32(ed + SO_GLOBAL, &ok), el = rd32(ed + SO_LOCAL, &ok);
        uintptr_t ed_dyn = ok ? dynamics(ed) : 0;
        if (!ok || !eg || !el || !ed_dyn)
            return;
        DWORD a[3] = {(DWORD)(eg + 0x10), (DWORD)(el + 0x10), (DWORD)(ed_dyn + HEADING_COPIES[0])};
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
        tlog("trace: watching Ed's global matrix %08lX, local matrix %08lX, dynamics heading %08lX for 4 s", a[0],
             a[1], a[2]);
        return;
    }
    if (GetTickCount() - g_tr_t0 < 4000)
        return;
    set_watch(g_tr_tid, NULL, 0);
    g_tr_on = 0;
    g_tr_done = 1;
    static const char *what[] = {"global matrix", "local matrix", "dynamics heading"};
    tlog("trace: %ld writes seen, %ld places (phase 1 = after the mouse read, 2 = after the view copy)", g_tr_total,
         g_tr_n);
    for (LONG i = 0; i < g_tr_n; i++) {
        char line[700];
        int len = wsprintfA(line, "trace: %s written before %08lX x%lu phases %lu; returns:", what[g_tr[i].dr],
                            g_tr[i].eip, g_tr[i].count, g_tr[i].phase_mask);
        int shown = 0;
        for (int k = 0; k < TRACE_STACK && shown < 16 && len < 640; k++)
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

static void vehicle_mouse(long *mouse_state, int valid)
{
    (void)mouse_state;
    (void)valid;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = g_prev.QuadPart ? (double)(now.QuadPart - g_prev.QuadPart) / g_qpf.QuadPart : 1.0 / 60;
    g_prev = now;
    if (dt <= 0 || dt > 0.1)
        dt = 1.0 / 60;

    uintptr_t veh = find_vehicle();
    if (veh != g_vehicle) {
        if (veh)
            tlog("vehicle: steering %08lX, smooth turning on", (unsigned long)veh);
        else
            tlog("vehicle: stopped steering");
        g_vehicle = veh;
        g_rate = 0;
        g_written = NAN;
        g_place.locked = 0;
    }
    if (!veh) {
        keys_on();
        return;
    }
    if (cfg.game_anims)
        keys_on();
    else
        keys_off();
    int l = held(0) || held(1) || held(2);
    int r = held(3) || held(4) || held(5);
    double target = (l - r) * cfg.speed;
    double a = cfg.ease > 0 ? 1.0 - exp(-dt / cfg.ease) : 1.0;
    g_rate += (target - g_rate) * a;
    if (target == 0 && fabs(g_rate) < 0.01)
        g_rate = 0;
    /* With GameAnimations the game still sees the keys, so Ed plays his steering animations, and its script turns
       the platform (and Ed) its own way too: whatever it turned since the last frame is taken back here. */
    double h = vehicle_heading(veh);
    double game_turn = (cfg.game_anims && !isnan(g_written) && !isnan(h)) ? h - g_written : 0.0;
    if (fabs(game_turn) > 0.5) /* not a turn of a few frames: the game placed it anew; follow that */
        game_turn = 0.0;
    double delta = g_rate * dt - game_turn;
    if (delta != 0 && !turn(veh, delta)) {
        if (!g_logged_bad) {
            g_logged_bad = 1;
            tlog("vehicle: platform's dynamics or matrices not readable; not turned");
        }
        g_written = NAN;
        return;
    }
    g_written = vehicle_heading(veh);
    hold_ed(veh, l || r);
    g_phase = 1;
    trace_frame();
}

/* Just before the frame is drawn (the view copy comes after the game's AI and its matrix updates): the game's
   steering script may have turned the platform and Ed again during this frame, after the mouse read. Without
   this, a frame now and then showed them where the game put them, so Ed flickered after a turn while the game
   finished its own step. The platform's turn is taken back (heading and matrices) and Ed's drawn (global) matrix
   is put at his held place. */
/* Put Ed at his held place: his drawn (global) matrix, his local matrix (in the part of the platform he hangs under,
   whose global pose is rebuilt from the platform's), and his dynamics' pose records. stats: count how far the game
   had moved him. */
static void put_ed(int stats)
{
    if (!g_vehicle || !g_place.locked)
        return;
    int ok = 1;
    uintptr_t ed = rd32(ADDR_PLAYER, &ok);
    uintptr_t ed_g = rd32(ed + SO_GLOBAL, &ok), ed_l = rd32(ed + SO_LOCAL, &ok);
    uintptr_t part = rd32(ed + SO_PARENT, &ok);
    uintptr_t glo = rd32(g_vehicle + SO_GLOBAL, &ok);
    uintptr_t ed_dyn = ok ? dynamics(ed) : 0;
    if (!ok || !mem_ok(ed_g, MATRIX_BYTES, WRITE_FLAGS) || !mem_ok(ed_l, MATRIX_BYTES, WRITE_FLAGS) ||
        !mem_ok(glo, MATRIX_BYTES, READ_FLAGS))
        return;
    pose v, w, e;
    pose_read(glo, &v);
    pose_mul(&v, &g_place.in_vehicle, &w);
    if (stats) {
        pose_read(ed_g, &e);
        double dy = atan2(e.r[0][1], e.r[0][0]) - atan2(w.r[0][1], w.r[0][0]);
        double off = fabs(remainder(dy, 2 * 3.14159265358979)) * 180.0 / 3.14159265358979;
        g_stat.frames++;
        if (off > 0.5)
            g_stat.moved++;
        if (off > g_stat.worst)
            g_stat.worst = off;
    }
    pose_write(ed_g, &w);
    uintptr_t part_l = part ? rd32(part + SO_LOCAL, &ok) : 0, part_g = part ? rd32(part + SO_GLOBAL, &ok) : 0;
    if (part && part != g_vehicle && ok && mem_ok(part_l, MATRIX_BYTES, READ_FLAGS) &&
        mem_ok(part_g, MATRIX_BYTES, WRITE_FLAGS) && rd32(part + SO_PARENT, &ok) == g_vehicle && ok) {
        pose pl, pg, el;
        pose_read(part_l, &pl);
        pose_mul(&v, &pl, &pg);
        pose_write(part_g, &pg);
        pose_in(&pg, &w, &el);
        pose_write(ed_l, &el);
    }
    if (ed_dyn) {
        float h = (float)atan2(w.r[0][1], w.r[0][0]);
        for (size_t i = 0; i < sizeof HEADING_COPIES / sizeof HEADING_COPIES[0]; i++) {
            volatile float *p = (volatile float *)(ed_dyn + HEADING_COPIES[i] - 0xC);
            p[0] = (float)w.p[0];
            p[1] = (float)w.p[1];
            p[2] = (float)w.p[2];
            p[3] = h;
        }
    }
}

/* After the view copy. Too late for what is drawn this frame (Ed is drawn before it: a test that lifted him here
   never showed), but it keeps the platform's heading where this module wants it for the next frame. */
static void vehicle_view(uint8_t *view)
{
    (void)view;
    g_phase = 2;
    if (!g_vehicle || isnan(g_written))
        return;
    double h = vehicle_heading(g_vehicle);
    if (isnan(h))
        return;
    double game_turn = h - g_written;
    if (game_turn != 0 && fabs(game_turn) < 0.5)
        turn(g_vehicle, -game_turn);
    put_ed(0);
    DWORD now = GetTickCount();
    if (now - g_stat.tick > 5000) {
        if (g_stat.moved)
            tlog("vehicle: %d of %d matrix builds for Ed had him turned off his place (up to %.0f deg); put back",
                 g_stat.moved, g_stat.frames, g_stat.worst);
        g_stat.tick = now;
        g_stat.frames = g_stat.moved = 0;
        g_stat.worst = 0;
    }
}

/* The game's matrix builder (cdecl, 4 arguments: the matrix block first). Its steering script turns Ed through
   it, during the game's own turn, to about the mirror image of the platform's heading; Ed is drawn from that
   before any later point this module gets. So right after it builds Ed's matrix, Ed is put back. */
#define ADDR_MATRIX_BUILD 0x47BEA0u
static const uint8_t SIG_MATRIX_BUILD[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24, 0x56, 0x8B, 0x75, 0x08};
static int g_build_hooked;

static int vehicle_hook(uint32_t addr, uint32_t *args, game_fn_t orig, uint32_t *ret)
{
    if (addr != ADDR_MATRIX_BUILD || !g_vehicle || !g_place.locked)
        return 0;
    *ret = orig(args[0], args[1], args[2], args[3]);
    int ok = 1;
    uintptr_t ed = rd32(ADDR_PLAYER, &ok);
    if (ok && (args[0] == rd32(ed + SO_GLOBAL, &ok) || args[0] == rd32(ed + SO_LOCAL, &ok)) && ok)
        put_ed(1);
    return 1;
}

static int vehicle_init(void *state)
{
    S = (struct vehicle_state *)state;
    if (S->magic != STATE_MAGIC || S->size != sizeof *S) {
        memset(S, 0, sizeof *S);
        S->magic = STATE_MAGIC;
        S->size = sizeof *S;
    }
    QueryPerformanceFrequency(&g_qpf);
    cfg.speed = ini_double(SECTION, "TurnSpeedDeg", 90.0) * (3.14159265358979 / 180.0);
    cfg.ease = ini_double(SECTION, "TurnEaseSeconds", 0.12);
    cfg.game_anims = ini_int(SECTION, "GameAnimations", 1);
    g_trace_cfg = ini_int(SECTION, "TraceEdWrites", 0);
    g_build_hooked = game_hook(ADDR_MATRIX_BUILD, SIG_MATRIX_BUILD, sizeof SIG_MATRIX_BUILD, 6);
    if (!g_build_hooked)
        tlog("vehicle: the game's matrix builder is not as expected; Ed may flicker during the game's own turns");
    cfg.state_lo = ini_int(SECTION, "SteerStateFirst", 188);
    cfg.state_hi = ini_int(SECTION, "SteerStateLast", 196);
    if (cfg.state_hi - cfg.state_lo >= 16)
        cfg.state_hi = cfg.state_lo + 15;
    GetPrivateProfileStringA(SECTION, "Vehicles", "IVP_Plate_forme_nourrie", cfg.names, sizeof cfg.names,
                             g_host->ini_path);
    tlog("vehicle: smooth steering, TurnSpeedDeg %.0f, TurnEaseSeconds %.2f, GameAnimations %d, steer states %d-%d, "
         "Vehicles '%s'", cfg.speed * 180.0 / 3.14159265358979, cfg.ease, cfg.game_anims, cfg.state_lo,
         cfg.state_hi, cfg.names);
    return 1;
}

static void vehicle_shutdown(void)
{
    trace_stop();
    keys_on();
}

const qol_module vehicle_module = {
    "Vehicle", sizeof(struct vehicle_state), vehicle_init, vehicle_shutdown, vehicle_mouse, vehicle_view, vehicle_hook,
};
