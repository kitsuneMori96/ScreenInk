// Win32 page context shim for ScreenInk.
//
// The overlay is a screen-wide transparent window, so "which page am I annotating?" is answered
// by the foreground window underneath it. This shim resolves the overlay HWND, reads the
// foreground window's HWND and title, and returns a stable 64-bit key for the active
// window/page. Browser tabs change the top-level window title, so Edge/Chrome tab switches also
// change the key; alt-tabbing back to the same window/title reproduces the same key.
//
// `GetForegroundWindow` still returns the underlying app while the overlay is interactive:
// the overlay is created with WS_EX_NOACTIVATE and never takes the foreground. If it ever is
// the foreground window (or there is none), the last known key is kept.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`): resolves the shell's opaque
// host token to the native HWND (same contract as `win/pen_win.c`).
extern void *ui_win_hwnd_for_host(uint64_t host);

static uint64_t g_last_key = 0ULL;

static uint64_t fnv1a_u16(const WCHAR *text, int len) {
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < len; i++) {
        h ^= (uint64_t)(uint16_t)text[i];
        h *= 1099511628211ULL;
    }
    h ^= (uint64_t)(unsigned int)len * 0x9E3779B97F4A7C15ULL;
    return h;
}

uint64_t screenink_page_current(uint64_t host) {
    HWND overlay = (HWND)ui_win_hwnd_for_host(host);
    HWND fg = GetForegroundWindow();
    if (!fg || fg == overlay) {
        return g_last_key;
    }
    // GetWindowTextW returns the caption of another process's top-level window without
    // sending a potentially blocking message to it. 512 WCHARs covers the Windows title limit.
    WCHAR title[512];
    int n = GetWindowTextW(fg, title, 512);
    if (n < 0) n = 0;
    if (n >= 512) n = 511;
    uint64_t k = fnv1a_u16(title, n) ^ ((uint64_t)(uintptr_t)fg * 0x9E3779B97F4A7C15ULL);
    if (k == 0ULL) k = 1ULL;
    g_last_key = k;
    return k;
}
