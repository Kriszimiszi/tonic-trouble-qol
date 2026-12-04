/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Loads build\winmm.dll by path and calls a few winmm functions through it,
 * comparing results with the real system winmm.dll. Exit code 0 = pass. */
#include <windows.h>
#include <stdio.h>

typedef DWORD(WINAPI *timeGetTime_t)(void);
typedef UINT(WINAPI *waveOutGetNumDevs_t)(void);
typedef UINT(WINAPI *joyGetNumDevs_t)(void);

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: proxy_test <path to proxy winmm.dll>\n");
        return 2;
    }
    char sys[MAX_PATH];
    GetSystemDirectoryA(sys, MAX_PATH);
    lstrcatA(sys, "\\winmm.dll");
    HMODULE real = LoadLibraryA(sys);
    HMODULE proxy = LoadLibraryA(argv[1]);
    if (!real || !proxy || real == proxy) {
        printf("FAIL: load real=%p proxy=%p (error %lu)\n", (void *)real, (void *)proxy, GetLastError());
        return 1;
    }
    int fails = 0;
    DWORD t1 = ((timeGetTime_t)GetProcAddress(proxy, "timeGetTime"))();
    DWORD t2 = ((timeGetTime_t)GetProcAddress(real, "timeGetTime"))();
    printf("timeGetTime proxy %lu real %lu\n", t1, t2);
    if (t2 - t1 > 1000) fails++;
    UINT w1 = ((waveOutGetNumDevs_t)GetProcAddress(proxy, "waveOutGetNumDevs"))();
    UINT w2 = ((waveOutGetNumDevs_t)GetProcAddress(real, "waveOutGetNumDevs"))();
    printf("waveOutGetNumDevs proxy %u real %u\n", w1, w2);
    if (w1 != w2) fails++;
    UINT j1 = ((joyGetNumDevs_t)GetProcAddress(proxy, "joyGetNumDevs"))();
    UINT j2 = ((joyGetNumDevs_t)GetProcAddress(real, "joyGetNumDevs"))();
    printf("joyGetNumDevs proxy %u real %u\n", j1, j2);
    if (j1 != j2) fails++;
    FARPROC ord2 = GetProcAddress(proxy, MAKEINTRESOURCEA(2));
    printf("ordinal-only export #2 present: %s\n", ord2 ? "yes" : "no");
    if (!ord2) fails++;
    printf(fails ? "FAIL (%d)\n" : "PASS\n", fails);
    Sleep(500); /* let the DLL's worker thread write its first log line */
    return fails ? 1 : 0;
}
