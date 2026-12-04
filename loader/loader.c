/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Tonic Trouble QoL mod - the loader (PC, English retail).
 *
 * Built as a winmm.dll proxy: every winmm export jumps straight to the real system winmm.dll,
 * so the game and its other DLLs keep working unchanged.
 *
 * This loader stays fixed for the whole game session. It
 *  - waits until the copy-protected game has unpacked its code and checks byte signatures,
 *  - hooks GetDeviceState on the game's DirectInput mouse (vtable slot; no game code patched),
 *  - replaces the game's 23-byte view-matrix copy at 0x442130 by an identical copy routine,
 *  - detours the game functions the core asks for (hook_function in core_api.h),
 *  - and hands all these events to the core, TTQoL.dll, which runs the feature modules.
 * The core is hot-reloaded: when TTQoL.dll or TTQoL.ini in the game folder changes,
 * the loader loads a fresh copy of the core and swaps it in between frames, keeping its state.
 *
 * Supported: TonicTrouble.exe SHA256 37631F2F..., image base 0x400000, running with
 * Tonic Trouble Fix 1.0.0. Contains no game code.
 */
#include "common.h"
#include "core_api.h"
#include "winmm_names.h"

/* ------------------------------------------------------------------ */
/* winmm proxy                                                          */
/* ------------------------------------------------------------------ */

/* Read by the jump stubs in winmm_stubs.S (symbol _g_winmm_real). */
__attribute__((used)) void *g_winmm_real[WINMM_EXPORT_COUNT];

static void __stdcall proxy_missing(void)
{
    MessageBoxA(NULL, "Tonic Trouble QoL: a winmm function could not be found in the system winmm.dll.",
                "Tonic Trouble QoL", MB_ICONERROR);
    ExitProcess(1);
}

static BOOL proxy_init(void)
{
    char path[MAX_PATH];
    UINT n = GetSystemDirectoryA(path, MAX_PATH);
    if (n == 0 || n > MAX_PATH - 12)
        return FALSE;
    lstrcatA(path, "\\winmm.dll");
    HMODULE real = LoadLibraryA(path);
    if (!real)
        return FALSE;
    for (int i = 0; i < WINMM_EXPORT_COUNT; i++) {
        FARPROC p = g_winmm_exports[i].name
                        ? GetProcAddress(real, g_winmm_exports[i].name)
                        : GetProcAddress(real, MAKEINTRESOURCEA(g_winmm_exports[i].ordinal));
        g_winmm_real[i] = p ? (void *)p : (void *)proxy_missing;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* loader settings and logging                                          */
/* ------------------------------------------------------------------ */

static int g_enabled = 1, g_log_on = 1;
static char g_dir[MAX_PATH], g_ini[MAX_PATH];
static HANDLE g_log = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_logcs;

static void tlog(const char *fmt, ...)
{
    if (g_log == INVALID_HANDLE_VALUE)
        return;
    char line[512];
    SYSTEMTIME st;
    GetLocalTime(&st);
    int n = snprintf(line, sizeof line, "%02d:%02d:%02d.%03d  ", st.wHour, st.wMinute, st.wSecond,
                     st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof line - n - 2, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof line - 3)
        n = sizeof line - 3;
    line[n++] = '\r';
    line[n++] = '\n';
    EnterCriticalSection(&g_logcs);
    DWORD w;
    WriteFile(g_log, line, n, &w, NULL);
    LeaveCriticalSection(&g_logcs);
}

static void load_loader_config(HMODULE self)
{
    GetModuleFileNameA(self, g_dir, MAX_PATH);
    char *slash = strrchr(g_dir, '\\');
    if (slash)
        *slash = 0;
    snprintf(g_ini, sizeof g_ini, "%s\\TTQoL.ini", g_dir);
    g_enabled = GetPrivateProfileIntA("General", "Enabled", 1, g_ini);
    g_log_on = GetPrivateProfileIntA("General", "Log", 1, g_ini);
}

static void open_log(void)
{
    if (!g_log_on)
        return;
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s\\TTQoL.log", g_dir);
    g_log = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

/* ------------------------------------------------------------------ */
/* exe recognition                                                      */
/* ------------------------------------------------------------------ */

static const struct {
    uintptr_t addr;
    uint8_t bytes[6];
} g_signatures[] = {
    {0x478F0F, {0x6A, 0x10, 0x50, 0xFF, 0x51, 0x24}}, /* mouse GetDeviceState(16 bytes) call */
    {0x424A90, {0x81, 0xEC, 0x88, 0x00, 0x00, 0x00}}, /* render camera built from camera object */
    {0x424950, {0x8B, 0x44, 0x24, 0x04, 0x83, 0xF8}}, /* camera slot getter */
};

static int exe_recognised(void)
{
    for (size_t i = 0; i < sizeof g_signatures / sizeof g_signatures[0]; i++) {
        if (!mem_ok(g_signatures[i].addr, 6, READ_FLAGS) ||
            memcmp((void *)g_signatures[i].addr, g_signatures[i].bytes, 6) != 0)
            return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* hot-reloadable core                                                  */
/* ------------------------------------------------------------------ */

#define CORE_NAME "TTQoL"
#define INI_NAME  "TTQoL.ini"

static CRITICAL_SECTION g_corecs; /* held around every call into the core and around the swap */
static struct {
    HMODULE mod;
    core_shutdown_t shutdown;
    core_mouse_t mouse;
    core_hook_t hook;
    core_view_t view;
    char path[MAX_PATH]; /* the live copy that is loaded */
} g_core;
static __attribute__((aligned(16))) uint8_t g_state[CORE_STATE_BYTES];
static core_host g_host;
static unsigned g_live_n;

static void delete_stale_copies(void)
{
    char pat[MAX_PATH], p[MAX_PATH];
    snprintf(pat, sizeof pat, "%s\\" CORE_NAME ".live*.dll", g_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        snprintf(p, sizeof p, "%s\\%s", g_dir, fd.cFileName);
        DeleteFileA(p);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

/* Load a fresh copy of the core (the original file stays free to be overwritten by the next build)
   and swap it in. Runs on the worker thread; the lock makes the swap happen between game frames. */
static void load_core(const char *why)
{
    char src[MAX_PATH], live[MAX_PATH];
    snprintf(src, sizeof src, "%s\\" CORE_NAME ".dll", g_dir);
    snprintf(live, sizeof live, "%s\\" CORE_NAME ".live%u.dll", g_dir, ++g_live_n);
    if (!CopyFileA(src, live, FALSE)) {
        tlog("core: could not copy %s (error %lu); keeping the current core", src, GetLastError());
        return;
    }
    HMODULE m = LoadLibraryA(live);
    core_init_t init = m ? (core_init_t)GetProcAddress(m, "core_init") : NULL;
    core_shutdown_t shutdown = m ? (core_shutdown_t)GetProcAddress(m, "core_shutdown") : NULL;
    core_mouse_t mouse = m ? (core_mouse_t)GetProcAddress(m, "core_mouse") : NULL;
    core_hook_t hook = m ? (core_hook_t)GetProcAddress(m, "core_hook") : NULL;
    core_view_t view = m ? (core_view_t)GetProcAddress(m, "core_view") : NULL;
    if (!init || !shutdown || !mouse || !hook || !view) {
        tlog("core: %s is not a usable core (error %lu); keeping the current core", src, GetLastError());
        if (m)
            FreeLibrary(m);
        DeleteFileA(live);
        return;
    }

    HMODULE old_mod = NULL;
    char old_path[MAX_PATH] = "";
    EnterCriticalSection(&g_corecs);
    int ok = init(&g_host);
    if (ok) {
        if (g_core.shutdown)
            g_core.shutdown();
        old_mod = g_core.mod;
        lstrcpyA(old_path, g_core.path);
        g_core.mod = m;
        g_core.shutdown = shutdown;
        g_core.mouse = mouse;
        g_core.hook = hook;
        g_core.view = view;
        lstrcpyA(g_core.path, live);
    }
    LeaveCriticalSection(&g_corecs);

    if (!ok) {
        tlog("core: %s refused to start (interface version?); keeping the current core", src);
        FreeLibrary(m);
        DeleteFileA(live);
        return;
    }
    tlog("core loaded (%s): %s", why, live);
    if (old_mod) { /* nobody can be inside it now: every call takes the lock and uses the new pointers */
        FreeLibrary(old_mod);
        DeleteFileA(old_path);
    }
}

/* change detection for the core DLL and the ini */
static ULONGLONG file_stamp(const char *name)
{
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\%s", g_dir, name);
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(p, GetFileExInfoStandard, &a))
        return 0;
    return ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime) ^
           ((ULONGLONG)a.nFileSizeLow << 7);
}

static ULONGLONG g_loaded_stamp, g_seen_stamp;
static int g_seen_polls;

static ULONGLONG watched_stamp(void) { return file_stamp(CORE_NAME ".dll") * 31 + file_stamp(INI_NAME); }

/* Called every 250 ms: reload once the files changed and then stayed unchanged for 0.5 s
   (so a build or an editor save has finished writing). */
static void poll_reload(void)
{
    ULONGLONG s = watched_stamp();
    if (s == g_loaded_stamp) {
        g_seen_polls = 0;
        return;
    }
    if (s != g_seen_stamp) {
        g_seen_stamp = s;
        g_seen_polls = 0;
        return;
    }
    if (++g_seen_polls < 2)
        return;
    g_loaded_stamp = s;
    load_core("files changed");
}

/* ------------------------------------------------------------------ */
/* view-matrix copy detour (0x442130)                                   */
/* ------------------------------------------------------------------ */

/* The whole view-matrix copy routine; we only detour it if it is exactly this (i.e. nobody else hooked it). */
static const uint8_t g_view_copy_bytes[23] = {0x8B, 0x44, 0x24, 0x04, 0x56, 0x8B, 0x74, 0x24, 0x0C, 0x57, 0x8D, 0x78,
                                              0x0C, 0xB9, 0x16, 0x00, 0x00, 0x00, 0xF3, 0xA5, 0x5F, 0x5E, 0xC3};

/* Replaces the game's view-matrix copy (cdecl: render camera, source block). Does the same 0x58-byte
   copy, then lets the core adjust the gameplay view. Returns the render camera like the original. */
static void *__cdecl hk_view_copy(uint8_t *gli, const uint8_t *src)
{
    memcpy(gli + 0x0C, src, 0x58);
    if ((uintptr_t)gli == *(volatile uint32_t *)ADDR_RENDER_CAM) {
        EnterCriticalSection(&g_corecs);
        if (g_core.view)
            g_core.view(gli + 0x0C);
        LeaveCriticalSection(&g_corecs);
    }
    return gli;
}

static void install_view_hook(void)
{
    uint8_t *p = (uint8_t *)ADDR_VIEW_COPY;
    if (!mem_ok(ADDR_VIEW_COPY, sizeof g_view_copy_bytes, READ_FLAGS) ||
        memcmp(p, g_view_copy_bytes, sizeof g_view_copy_bytes) != 0) {
        tlog("view copy routine at %08X is not as expected (hooked by something else?). "
             "Features that change the view (tilt, direct camera) are off.", ADDR_VIEW_COPY);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 8, PAGE_EXECUTE_READWRITE, &old)) {
        tlog("VirtualProtect failed on %08X (error %lu). Features that change the view are off.", ADDR_VIEW_COPY,
             GetLastError());
        return;
    }
    /* 5-byte JMP, written as one atomic 8-byte store (the routine is 16-byte aligned) */
    union {
        uint8_t b[8];
        LONG64 q;
    } cur, patch;
    memcpy(cur.b, p, 8);
    patch = cur;
    int32_t rel = (int32_t)((uintptr_t)hk_view_copy - (ADDR_VIEW_COPY + 5));
    patch.b[0] = 0xE9;
    memcpy(patch.b + 1, &rel, 4);
    InterlockedCompareExchange64((volatile LONG64 *)p, patch.q, cur.q);
    VirtualProtect(p, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 8);
    tlog("view hook installed at %08X", ADDR_VIEW_COPY);
}

/* ------------------------------------------------------------------ */
/* game function detours asked for by the core (host->hook_function)    */
/* ------------------------------------------------------------------ */
/* Each detour is a 5-byte JMP to one of the thunks below, which calls the core's core_hook under the core
   lock (or the original, when no core is loaded). Detours stay for the whole session, so a hot-reloaded core
   finds them in place; the original runs from a copy of its first bytes followed by a JMP back. */

#define MAX_HOOKS 16
static struct {
    uint32_t addr;
    game_fn_t orig;
} g_hooks[MAX_HOOKS];
static volatile LONG g_nhooks;

static uint32_t run_hook(int i, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t args[4] = {a, b, c, d}, r;
    EnterCriticalSection(&g_corecs);
    if (g_core.hook)
        r = g_core.hook(g_hooks[i].addr, args, g_hooks[i].orig);
    else
        r = g_hooks[i].orig(a, b, c, d);
    LeaveCriticalSection(&g_corecs);
    return r;
}

#define HOOK_THUNK(n)                                                                                       \
    static uint32_t __cdecl hook_thunk##n(uint32_t a, uint32_t b, uint32_t c, uint32_t d)                   \
    {                                                                                                       \
        return run_hook(n, a, b, c, d);                                                                     \
    }
HOOK_THUNK(0)
HOOK_THUNK(1)
HOOK_THUNK(2)
HOOK_THUNK(3)
HOOK_THUNK(4)
HOOK_THUNK(5)
HOOK_THUNK(6)
HOOK_THUNK(7)
HOOK_THUNK(8)
HOOK_THUNK(9)
HOOK_THUNK(10)
HOOK_THUNK(11)
HOOK_THUNK(12)
HOOK_THUNK(13)
HOOK_THUNK(14)
HOOK_THUNK(15)
static const game_fn_t g_thunks[MAX_HOOKS] = {hook_thunk0,  hook_thunk1,  hook_thunk2,  hook_thunk3,
                                              hook_thunk4,  hook_thunk5,  hook_thunk6,  hook_thunk7,
                                              hook_thunk8,  hook_thunk9,  hook_thunk10, hook_thunk11,
                                              hook_thunk12, hook_thunk13, hook_thunk14, hook_thunk15};

/* Called by the core during core_init, so with the core lock held. */
static int hook_function(uint32_t addr, const uint8_t *sig, uint32_t sig_len, uint32_t steal_len)
{
    for (LONG i = 0; i < g_nhooks; i++)
        if (g_hooks[i].addr == addr)
            return 1;
    if (g_nhooks >= MAX_HOOKS) {
        tlog("game function %08X: no detour slot left (%d in use); not hooked", addr, MAX_HOOKS);
        return 0;
    }
    if (!sig || sig_len > 16 || steal_len < 5 || steal_len > sig_len)
        return 0;
    uint8_t *p = (uint8_t *)(uintptr_t)addr;
    if (!mem_ok(addr, sig_len < 8 ? 8 : sig_len, READ_FLAGS) || memcmp(p, sig, sig_len) != 0) {
        tlog("game function %08X is not as expected (hooked by something else?); not hooked", addr);
        return 0;
    }
    uint8_t *tramp = VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp)
        return 0;
    memcpy(tramp, p, steal_len);
    tramp[steal_len] = 0xE9;
    int32_t back = (int32_t)((addr + steal_len) - ((uintptr_t)tramp + steal_len + 5));
    memcpy(tramp + steal_len + 1, &back, 4);
    FlushInstructionCache(GetCurrentProcess(), tramp, 32);

    LONG n = g_nhooks;
    g_hooks[n].addr = addr;
    g_hooks[n].orig = (game_fn_t)(void *)tramp;
    MemoryBarrier();
    DWORD old;
    if (!VirtualProtect(p, 8, PAGE_EXECUTE_READWRITE, &old)) {
        tlog("VirtualProtect failed on %08X (error %lu); not hooked", addr, GetLastError());
        VirtualFree(tramp, 0, MEM_RELEASE);
        return 0;
    }
    g_nhooks = n + 1;
    /* 5-byte JMP, written as one 8-byte compare-exchange (the rest of the 8 bytes is kept) */
    union {
        uint8_t b[8];
        LONG64 q;
    } cur, patch;
    memcpy(cur.b, p, 8);
    patch = cur;
    int32_t rel = (int32_t)((uintptr_t)g_thunks[n] - (addr + 5));
    patch.b[0] = 0xE9;
    memcpy(patch.b + 1, &rel, 4);
    InterlockedCompareExchange64((volatile LONG64 *)p, patch.q, cur.q);
    VirtualProtect(p, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 8);
    tlog("game function %08X hooked", addr);
    return 1;
}

/* ------------------------------------------------------------------ */
/* DirectInput mouse hook                                               */
/* ------------------------------------------------------------------ */

typedef HRESULT(__stdcall *GetDeviceState_t)(void *self, DWORD cb, void *data);
typedef HRESULT(__stdcall *GetCapabilities_t)(void *self, void *caps);

#define MAX_VTABLES 8
static struct {
    void **vtbl;
    GetDeviceState_t orig;
} g_vt[MAX_VTABLES];
static volatile LONG g_nvt;

static HRESULT __stdcall hk_GetDeviceState(void *self, DWORD cb, void *data)
{
    void **vt = *(void ***)self;
    GetDeviceState_t orig = NULL;
    for (LONG i = 0; i < g_nvt; i++)
        if (g_vt[i].vtbl == vt)
            orig = g_vt[i].orig;
    if (!orig)
        return E_FAIL;

    HRESULT hr = orig(self, cb, data);
    if (cb == 16 || cb == 20) { /* DIMOUSESTATE / DIMOUSESTATE2 */
        EnterCriticalSection(&g_corecs);
        if (g_core.mouse)
            g_core.mouse((long *)data, SUCCEEDED(hr) && data);
        LeaveCriticalSection(&g_corecs);
    }
    return hr;
}

static int is_mouse(void *dev)
{
    void **vt = *(void ***)dev;
    if (!mem_ok((uintptr_t)vt, 10 * sizeof(void *), READ_FLAGS))
        return 0;
    DWORD caps[11] = {0}; /* DIDEVCAPS (DirectX 5+) */
    caps[0] = sizeof caps;
    HRESULT hr = ((GetCapabilities_t)vt[3])(dev, caps);
    if (FAILED(hr)) { /* DirectX 3 sized struct */
        caps[0] = 24;
        hr = ((GetCapabilities_t)vt[3])(dev, caps);
    }
    if (FAILED(hr))
        return 0;
    DWORD type = caps[2] & 0xFF;
    return type == 2 /* DIDEVTYPE_MOUSE */ || type == 0x12 /* DI8DEVTYPE_MOUSE */;
}

static void hook_mouse_devices(void)
{
    for (unsigned i = 0; i < 20; i++) {
        uintptr_t e = ADDR_INPUT_DEVICES + i * INPUT_DEVICE_STRIDE;
        if (!mem_ok(e, 12, READ_FLAGS))
            continue;
        int use_second = *(volatile uint16_t *)(e + 8) != 0;
        uintptr_t dev = *(volatile uint32_t *)(e + (use_second ? 4 : 0));
        if (!dev || !mem_ok(dev, 4, READ_FLAGS))
            continue;
        void **vt = *(void ***)dev;
        if (!mem_ok((uintptr_t)vt, 10 * sizeof(void *), READ_FLAGS) || vt[9] == (void *)hk_GetDeviceState)
            continue;
        if (!is_mouse((void *)dev))
            continue;
        if (g_nvt >= MAX_VTABLES) {
            tlog("too many device vtables; not hooking device %u", i);
            continue;
        }
        /* record first, then patch, so the hook always finds its original */
        g_vt[g_nvt].vtbl = vt;
        g_vt[g_nvt].orig = (GetDeviceState_t)vt[9];
        MemoryBarrier();
        InterlockedIncrement(&g_nvt);
        DWORD old;
        if (VirtualProtect(&vt[9], sizeof(void *), PAGE_READWRITE, &old)) {
            vt[9] = (void *)hk_GetDeviceState;
            VirtualProtect(&vt[9], sizeof(void *), old, &old);
            tlog("hooked mouse GetDeviceState: device %u, interface %08X, vtable %08X", i, (unsigned)dev,
                 (unsigned)(uintptr_t)vt);
        } else {
            tlog("VirtualProtect failed on vtable %08X (error %lu)", (unsigned)(uintptr_t)vt, GetLastError());
        }
    }
}

/* ------------------------------------------------------------------ */
/* startup                                                              */
/* ------------------------------------------------------------------ */

static DWORD WINAPI worker(LPVOID unused)
{
    (void)unused;
    open_log();
    tlog("Tonic Trouble QoL loader started (core interface %d). Edit " CORE_NAME ".dll or " INI_NAME
         " while playing: changes are picked up within a second.", CORE_API_VERSION);

    int waited = 0;
    while (!exe_recognised()) {
        if (++waited > 1200) { /* 2 minutes */
            tlog("TonicTrouble.exe not recognised (unsupported version?). The mod stays off.");
            return 0;
        }
        Sleep(100);
    }
    tlog("game code recognised after %.1fs", waited / 10.0);

    g_host.version = CORE_API_VERSION;
    g_host.log = tlog;
    g_host.state = g_state;
    g_host.state_size = sizeof g_state;
    g_host.game_dir = g_dir;
    g_host.ini_path = g_ini;
    g_host.hook_function = hook_function;
    delete_stale_copies();
    g_loaded_stamp = g_seen_stamp = watched_stamp();
    load_core("game start");
    install_view_hook();

    for (unsigned tick = 0;; tick++) {
        if (tick % 4 == 0)
            hook_mouse_devices();
        poll_reload();
        Sleep(250);
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        if (!proxy_init()) {
            MessageBoxA(NULL, "Tonic Trouble QoL: could not load the system winmm.dll.", "Tonic Trouble QoL",
                        MB_ICONERROR);
            return FALSE;
        }
        InitializeCriticalSection(&g_logcs);
        InitializeCriticalSection(&g_corecs);
        load_loader_config(inst);
        if (g_enabled) {
            HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
            if (t)
                CloseHandle(t);
        }
    }
    return TRUE;
}
