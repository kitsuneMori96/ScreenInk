// Win32 shortcut hotkey shim for ScreenInk.
//
// The overlay is an `OverlayHud` (`WS_EX_NOACTIVATE`): it never receives keyboard focus, so
// `ui` window-scoped keys never fire. While the overlay is interactive (drawing mode) these
// helpers register the shortcut keys as Win32 hotkeys on the overlay window; the resulting
// `WM_HOTKEY` is delivered to `ui`'s window procedure as a `KeyIn.Hotkey { id }` event.
// `shortcut.blood` clears them again before returning to pass-through, so keys are only
// captured while drawing.
//
// Kept deliberately small: register / clear only; the key table lives in `config.blood` and
// `shortcut.blood`.

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`): resolves the shell's opaque
// host token to the native HWND.
extern void *ui_win_hwnd_for_host(uint64_t host);

#define SHORTCUT_MAX 32u

static HWND g_shortcut_hwnd;
static UINT g_shortcut_ids[SHORTCUT_MAX];
static uint32_t g_shortcut_count;

static void shortcut_clear_ids(void) {
    if (g_shortcut_hwnd != NULL && IsWindow(g_shortcut_hwnd)) {
        for (uint32_t i = 0u; i < g_shortcut_count; ++i) {
            (void)UnregisterHotKey(g_shortcut_hwnd, (int)g_shortcut_ids[i]);
        }
    }
    g_shortcut_hwnd = NULL;
    g_shortcut_count = 0u;
}

// Registers one shortcut. `mods` uses the `ui` host event bits (`UI_MOD_*`: bit 0 Cmd = physical
// Ctrl, bit 1 Shift, bit 2 Option = Alt, bit 3 Ctrl = Super/Win), matching
// `blood_ui_register_hotkey`. Returns 1 on success, 0 when the host has no window, the table is
// full, or another app already owns the combination.
int32_t screenink_shortcut_register(uint64_t host, uint32_t id, uint32_t vk, uint32_t mods) {
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (hwnd == NULL || !IsWindow(hwnd)) return 0;
    if (g_shortcut_hwnd != hwnd) shortcut_clear_ids();
    if (g_shortcut_count >= SHORTCUT_MAX) return 0;

    // Replace a previous registration with the same id on this window.
    for (uint32_t i = 0u; i < g_shortcut_count; ++i) {
        if (g_shortcut_ids[i] == id) {
            (void)UnregisterHotKey(hwnd, (int)id);
            g_shortcut_ids[i] = g_shortcut_ids[g_shortcut_count - 1u];
            g_shortcut_count--;
            break;
        }
    }

    UINT fs = MOD_NOREPEAT;
    if ((mods & 1u) != 0u) fs |= MOD_CONTROL;
    if ((mods & 2u) != 0u) fs |= MOD_SHIFT;
    if ((mods & 4u) != 0u) fs |= MOD_ALT;
    if ((mods & 8u) != 0u) fs |= MOD_WIN;
    if (!RegisterHotKey(hwnd, (int)id, fs, (UINT)vk)) return 0;

    g_shortcut_hwnd = hwnd;
    g_shortcut_ids[g_shortcut_count] = id;
    g_shortcut_count++;
    return 1;
}

void screenink_shortcut_clear(void) {
    shortcut_clear_ids();
}
