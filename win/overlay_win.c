// Win32 click-through shim for ScreenInk.
//
// `ui` 0.0.22 treats `ignores_mouse` as an open-time `OverlayHud` property: the shell sets
// `WS_EX_LAYERED | WS_EX_TRANSPARENT` at creation and answers `WM_NCHITTEST` with
// `HTTRANSPARENT`. ScreenInk opens the overlay interactive (no ignore flag) and switches
// pass-through at runtime by toggling those extended styles on the existing HWND, so the
// DComposition/D3D12/DirectWrite stack and the window handle stay alive across `Alt+Z` / HUD
// mode switches. The window's internal `ignores_mouse` stays false; the OS skips hit-testing
// the window while `WS_EX_TRANSPARENT` is set.
//
// Keep this file deliberately small: resolve the host token to HWND and toggle the style bits.

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`): resolves the shell's opaque
// host token to the native HWND (same contract as `win/pen_win.c`).
extern void *ui_win_hwnd_for_host(uint64_t host);

static HANDLE instance;
int32_t screenink_overlay_claim(void) {
    instance = CreateMutexW(NULL, FALSE, L"Local\\ScreenInk.Overlay");
    if (!instance) return -1;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return 1;
    CloseHandle(instance);
    instance = NULL;
    return 0;
}

void screenink_overlay_release(void) {
    CloseHandle(instance);
    instance = NULL;
}

int32_t screenink_overlay_can_draw(uint64_t host) {
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    LONG_PTR ex = hwnd ? GetWindowLongPtrW(hwnd, GWL_EXSTYLE) : 0;
    return ex && !(ex & WS_EX_TRANSPARENT) && IsWindowVisible(hwnd) && !IsIconic(hwnd);
}

// Per-user preference. Invalid or absent values fall back to the default brush.
static const WCHAR brush_key[] = L"Software\\ScreenInk";
uint32_t screenink_overlay_load_brush(void) {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, brush_key, L"Brush", RRF_RT_REG_DWORD,
        NULL, &value, &size) == ERROR_SUCCESS ? value : 0;
}

int32_t screenink_overlay_save_brush(uint32_t code) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, brush_key, L"Brush", REG_DWORD,
        &code, sizeof(code)) == ERROR_SUCCESS;
}

// Query physical pixels before the UI shell initializes process DPI awareness.
float screenink_overlay_primary_metric(int32_t axis) {
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    float value = axis == 2 ? (float)GetDpiForSystem() : (float)GetSystemMetrics(axis == 0 ? SM_CXSCREEN : SM_CYSCREEN);
    if (old) SetThreadDpiAwarenessContext(old);
    return value;
}

// Enables (`enabled != 0`) or clears mouse click-through on the overlay window behind `host`.
// Returns 1 on success, 0 when the host has no live window or Win32 rejects the style update.
int32_t screenink_overlay_set_click_through(uint64_t host, int32_t enabled) {
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (hwnd == NULL || !IsWindow(hwnd)) return 0;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR pass_bits = (LONG_PTR)(WS_EX_LAYERED | WS_EX_TRANSPARENT);
    LONG_PTR next = enabled ? (ex | pass_bits) : (ex & ~pass_bits);
    if (next == ex) return 1;

    SetLastError(0);
    LONG_PTR prev = SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next);
    if (prev == 0 && GetLastError() != 0) return 0;
    // Apply the cached extended style immediately without moving, resizing or activating.
    if (!SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                      SWP_NOOWNERZORDER | SWP_FRAMECHANGED)) {
        return 0;
    }
    return 1;
}
