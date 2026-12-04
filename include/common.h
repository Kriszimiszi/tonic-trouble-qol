/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared by the loader (winmm.dll), the core and every module (TTQoL.dll): safe memory access and the
   game addresses for the supported TonicTrouble.exe (see docs/research/02-camera-memory-map.md). */
#ifndef TTQOL_COMMON_H
#define TTQOL_COMMON_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define READ_FLAGS (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | \
                    PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)
#define WRITE_FLAGS (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)

static inline int mem_ok(uintptr_t p, size_t n, DWORD flags)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (p < 0x10000 || !VirtualQuery((void *)p, &mbi, sizeof mbi))
        return 0;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !(mbi.Protect & flags))
        return 0;
    return p + n <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
}

static inline uintptr_t rd32(uintptr_t a, int *ok)
{
    if (!*ok || !mem_ok(a, 4, READ_FLAGS)) {
        *ok = 0;
        return 0;
    }
    return *(volatile uint32_t *)a;
}

static inline float rdf(uintptr_t a) { return *(volatile float *)a; }

#define ADDR_CAM_SLOTS      0x8C2684u /* -> camera slot table; slot 1 holds the camera object */
#define ADDR_INPUT_DEVICES  0x5117E4u /* game's DirectInput device table, 20 entries */
#define INPUT_DEVICE_STRIDE 0x254u
#define ADDR_RENDER_CAM     0x4EADC4u /* -> render camera of the gameplay view */
#define ADDR_VIEW_COPY      0x442130u /* copies the 0x58-byte view matrix into render camera +0x0C */
#define SET_LOOK_FLAG       0x20u     /* 0 normally, -3.0 while Look (first person) is held */
#define SET_AIM_HEIGHT      0x2Cu     /* camera aims at Ed's origin + this much up (1.35) */
#define SET_ORBIT_ANGLE     0x40u     /* target orbit angle (radians), 0 = follow Ed */

#endif
