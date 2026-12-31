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
#include <wchar.h>

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`): resolves the shell's opaque
// host token to the native HWND (same contract as `win/pen_win.c`).
extern void *ui_win_hwnd_for_host(uint64_t host);

// This out-of-context hook runs on the UI thread that owns the overlay HWND.
static HWINEVENTHOOK paper_hook;
extern uint64_t ui_win_post_wake(uint64_t host);
static HWINEVENTHOOK title_hook;
static uint64_t event_host;
static DWORD watched_thread;
// Coalesce notifications on the runner thread. Foreground changes also retry hotkeys.
enum { TITLE_CHANGED = 1, FOREGROUND_CHANGED = 2 };
static int32_t pending_change;

static void notify_change(int32_t change) {
    int32_t previous = pending_change;
    if (change > previous) pending_change = change;
    if (!previous) (void)ui_win_post_wake(event_host);
}

int32_t screenink_overlay_take_changes(void) {
    int32_t result = pending_change;
    pending_change = 0;
    return result;
}

static void CALLBACK title_changed(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG object, LONG child, DWORD thread, DWORD time) {
    (void)event; (void)thread; (void)time;
    if (hook == title_hook && object == OBJID_WINDOW && child == CHILDID_SELF &&
        hwnd && hwnd == GetForegroundWindow()) notify_change(TITLE_CHANGED);
}

void screenink_overlay_watch_title(int32_t enabled) {
    DWORD thread = enabled ? GetWindowThreadProcessId(GetForegroundWindow(), NULL) : 0;
    if (thread == watched_thread) return;
    if (title_hook) UnhookWinEvent(title_hook);
    title_hook = NULL;
    watched_thread = 0;
    if (!thread) return;
    title_hook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE,
        NULL, title_changed, 0, thread, WINEVENT_OUTOFCONTEXT);
    if (title_hook) watched_thread = thread;
}
static HWND paper_hwnd;
static UINT paper_id;
static UINT paper_vk;
static BOOL paper_registered;
static BOOL paper_drawing;

static BOOL onecommander_foreground(void) {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (!pid) return FALSE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return FALSE;
    WCHAR path[32768];
    DWORD length = ARRAYSIZE(path);
    BOOL found = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!found) return FALSE;
    const WCHAR *name = wcsrchr(path, L'\\');
    return CompareStringOrdinal(name ? name + 1 : path, -1, L"OneCommander.exe", -1, TRUE) == CSTR_EQUAL;
}

static BOOL paper_allowed(void) {
    return paper_drawing || !onecommander_foreground();
}

static void sync_paper_hotkey(void) {
    if (!paper_allowed()) {
        if (paper_registered && UnregisterHotKey(paper_hwnd, paper_id)) {
            paper_registered = FALSE;
        }
    } else if (!paper_registered) {
        paper_registered = RegisterHotKey(paper_hwnd, paper_id, MOD_ALT | MOD_NOREPEAT, paper_vk);
    }
}

static void CALLBACK paper_foreground_changed(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG object, LONG child, DWORD thread, DWORD time) {
    (void)event; (void)hwnd; (void)object; (void)child; (void)thread; (void)time;
    if (hook == paper_hook && paper_hwnd) {
        sync_paper_hotkey();
        notify_change(FOREGROUND_CHANGED);
    }
}

void screenink_overlay_stop_paper_hotkey(void) {
    screenink_overlay_watch_title(0);
    pending_change = 0;
    event_host = 0;
    if (paper_hook) UnhookWinEvent(paper_hook);
    paper_hook = NULL;
    if (paper_registered) UnregisterHotKey(paper_hwnd, paper_id);
    paper_registered = FALSE;
    paper_drawing = FALSE;
    paper_hwnd = NULL;
}

int32_t screenink_overlay_start_paper_hotkey(uint64_t host, uint32_t id, uint32_t vk) {
    screenink_overlay_stop_paper_hotkey();
    paper_hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (!paper_hwnd) return 0;
    event_host = host;
    paper_id = id;
    paper_vk = vk;
    paper_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        NULL, paper_foreground_changed, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (!paper_hook) return 0;
    sync_paper_hotkey();
    return 1;
}

int32_t screenink_overlay_paper_allowed(void) {
    // Recheck queued WM_HOTKEY messages against the current ownership rule.
    return paper_allowed();
}

void screenink_overlay_paper_mode(int32_t drawing) {
    paper_drawing = drawing != 0;
    if (paper_hook) sync_paper_hotkey();
}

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
    // Rewriting GWL_EXSTYLE can leave WS_EX_TOPMOST set while dropping the HWND out of the
    // topmost z-order band, so normal application windows end up covering the overlay. Re-apply
    // HWND_TOPMOST explicitly (instead of SWP_NOZORDER) and flush the cached style without
    // moving, resizing or activating.
    if (!SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                      SWP_NOOWNERZORDER | SWP_FRAMECHANGED)) {
        return 0;
    }
    return 1;
}
