// Win32 pen pressure shim for ScreenInk.
//
// `ui` 0.0.22 delivers Win32 mouse messages to `InputEvent` and has no pressure field. This
// shim subclasses the overlay window and turns pen `WM_POINTER` input into the left-button mouse
// messages `ui` already understands, while recording the pressure that belongs to each
// translated message. The Blood side asks for the pressure matching an `InputEvent.time_ns`.
//
// Touch pointers are swallowed so they never get promoted to mouse input (palm rejection);
// other pointer types are passed to the original window procedure untouched.
//
// Keep this file deliberately small: lifecycle + pointer translation + a timestamped ring
// buffer. Domain rules (width curves, fallback to speed) live in `ink.blood`.

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>
#include <string.h>

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`): resolves the shell's opaque
// host token to the native HWND. The package is pinned to the compiler toolchain in
// package.blood, so this symbol is part of the verified dependency ABI.
extern void *ui_win_hwnd_for_host(uint64_t host);

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`); same monotonic clock domain as
// `InputEvent.time_ns`.
extern uint64_t blood_ui_now_ns(void);

#define PEN_HISTORY_CAP 128u
#define PEN_PRESSURE_MAX 1024
// The promoted mouse event is pushed synchronously by SendMessageW, so its timestamp is only
// microseconds after the sample. A tight window keeps a later real mouse event from picking up
// the last pen pressure.
#define PEN_SAMPLE_MAX_AGE_NS 2000000ull

typedef struct PenSample {
    uint64_t t_ns;
    int32_t pressure; // -1 = no pen pressure for this sample, else 0..PEN_PRESSURE_MAX
} PenSample;

typedef enum PenPointerResult {
    PEN_PTR_PASS = 0,    // not touch/pen: let the previous window procedure see the message
    PEN_PTR_SWALLOW = 1, // touch/pen handled here: suppress Win32 mouse promotion and duplicates
} PenPointerResult;

static WNDPROC g_prev_proc;
static HWND g_hwnd;
static UINT32 g_active_pointer; // pointer id of the pen currently in contact, 0 = none
static PenSample g_history[PEN_HISTORY_CAP];
static uint32_t g_history_head;  // next slot to write
static uint32_t g_history_count;

static void pen_history_reset(void) {
    g_history_head = 0u;
    g_history_count = 0u;
    g_active_pointer = 0u;
}

static int32_t pen_clamp(int32_t raw) {
    if (raw < 0) return 0;
    if (raw > PEN_PRESSURE_MAX) return PEN_PRESSURE_MAX;
    return raw;
}

static void pen_record(int32_t pressure) {
    g_history[g_history_head].t_ns = blood_ui_now_ns();
    g_history[g_history_head].pressure = pressure;
    g_history_head = (g_history_head + 1u) % PEN_HISTORY_CAP;
    if (g_history_count < PEN_HISTORY_CAP) g_history_count++;
}

// Interprets pointer messages for pens. Touch is swallowed so it never gets promoted to mouse
// input (palm rejection); other pointer types pass through to the wrapped window procedure.
static PenPointerResult pen_handle_pointer(HWND hwnd, UINT msg, WPARAM wp) {
    UINT32 pointer_id = (UINT32)(wp & 0xFFFFu);
    POINTER_INFO base;
    memset(&base, 0, sizeof(base));
    if (!GetPointerInfo(pointer_id, &base)) return PEN_PTR_PASS;
    if (base.pointerType == PT_TOUCH) return PEN_PTR_SWALLOW;
    if (base.pointerType != PT_PEN) return PEN_PTR_PASS;

    POINTER_PEN_INFO info;
    memset(&info, 0, sizeof(info));
    info.pointerInfo = base;
    if (!GetPointerPenInfo(pointer_id, &info)) {
        info.penMask = 0;
        info.pressure = 0u;
    }

    POINTER_FLAGS flags = info.pointerInfo.pointerFlags;
    // Only the primary pen tip draws. Hover, barrel presses and an inverted eraser end do not
    // create contact, so they behave like hover moves (toolbar feedback only).
    bool contact = (flags & POINTER_FLAG_INCONTACT) != 0u && (flags & POINTER_FLAG_FIRSTBUTTON) != 0u;
    bool has_pressure = (info.penMask & PEN_MASK_PRESSURE) != 0u;
    int32_t raw = has_pressure ? pen_clamp((int32_t)info.pressure) : -1;

    POINT client = info.pointerInfo.ptPixelLocation;
    if (!ScreenToClient(hwnd, &client)) {
        client.x = 0;
        client.y = 0;
    }
    LPARAM mouse_lp = MAKELPARAM((int16_t)client.x, (int16_t)client.y);

    if (msg == WM_POINTERDOWN) {
        if (contact) {
            g_active_pointer = pointer_id;
            // Record before SendMessage: the nested mouse message picks up this pressure.
            pen_record(raw);
            (void)SendMessageW(hwnd, WM_LBUTTONDOWN, (WPARAM)MK_LBUTTON, mouse_lp);
        } else {
            pen_record(-1);
            (void)SendMessageW(hwnd, WM_MOUSEMOVE, 0u, mouse_lp);
        }
        return PEN_PTR_SWALLOW;
    }

    if (msg == WM_POINTERUPDATE) {
        if (g_active_pointer == pointer_id && contact) {
            pen_record(raw);
            (void)SendMessageW(hwnd, WM_MOUSEMOVE, (WPARAM)MK_LBUTTON, mouse_lp);
        } else if (g_active_pointer == 0u) {
            // Hover: keep toolbar feedback alive, but do not leak a previous pen pressure.
            pen_record(-1);
            (void)SendMessageW(hwnd, WM_MOUSEMOVE, 0u, mouse_lp);
        } else if (g_active_pointer == pointer_id) {
            // Contact ended without WM_POINTERUP; close the gesture so ui does not stay captured.
            (void)SendMessageW(hwnd, WM_LBUTTONUP, 0u, mouse_lp);
            pen_record(-1);
            g_active_pointer = 0u;
        }
        return PEN_PTR_SWALLOW;
    }

    if (msg == WM_POINTERUP) {
        if (g_active_pointer == pointer_id) {
            (void)SendMessageW(hwnd, WM_LBUTTONUP, 0u, mouse_lp);
            pen_record(-1);
            g_active_pointer = 0u;
        }
        return PEN_PTR_SWALLOW;
    }

    return PEN_PTR_PASS;
}

static LRESULT CALLBACK pen_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP) {
        if (pen_handle_pointer(hwnd, msg, wp) == PEN_PTR_SWALLOW) return 0;
    }
    // Windows sometimes posts a synthetic mouse move at the physical cursor while a pen is in
    // contact. It has no left button and is not one of our translated messages; letting it
    // through would make `ui` deliver a hover `Move` that extends the active pen stroke.
    if (msg == WM_MOUSEMOVE && g_active_pointer != 0u && (wp & MK_LBUTTON) == 0u) {
        return 0;
    }

    WNDPROC prev = g_prev_proc;
    if (prev != NULL) {
        LRESULT result = CallWindowProcW(prev, hwnd, msg, wp, lp);
        if (msg == WM_NCDESTROY && hwnd == g_hwnd) {
            g_prev_proc = NULL;
            g_hwnd = NULL;
            pen_history_reset();
        }
        return result;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// `host` is the opaque shell token from `Runner.window_handle` (and `Window.register_hotkey`),
// not the HWND itself. Returns 1 when the subclass is installed, 0 when the host has no window
// yet (or is headless) or the subclass could not be set.
int32_t screenink_pen_attach(uint64_t host) {
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (hwnd == NULL || !IsWindow(hwnd)) return 0;
    if (hwnd == g_hwnd && g_prev_proc != NULL) return 1;

    // Switching overlay modes destroys the old HWND. If it is still alive, restore its
    // procedure before moving the subclass to the new window.
    if (g_hwnd != NULL && g_prev_proc != NULL && IsWindow(g_hwnd)) {
        (void)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)g_prev_proc);
    }
    g_hwnd = NULL;
    g_prev_proc = NULL;
    pen_history_reset();

    SetLastError(0);
    LONG_PTR prev = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)pen_subclass_proc);
    if (prev == 0 && GetLastError() != 0) return 0;
    g_prev_proc = (WNDPROC)prev;
    g_hwnd = hwnd;
    return 1;
}

void screenink_pen_detach(void) {
    if (g_hwnd != NULL && g_prev_proc != NULL && IsWindow(g_hwnd)) {
        (void)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)g_prev_proc);
    }
    g_hwnd = NULL;
    g_prev_proc = NULL;
    pen_history_reset();
}

// Pressure for the translated pointer message closest to `t_ns` (the `InputEvent.time_ns` of
// the mouse event produced by this shim). Returns -1 when that sample was not a pressure pen
// (hover, lift, protocol without pressure) or is too old to belong to this event. A matched
// sample is consumed so a later real mouse event cannot reuse it.
int32_t screenink_pen_pressure_at(uint64_t t_ns) {
    if (g_history_count == 0u) return -1;
    uint64_t best_diff = UINT64_MAX;
    uint32_t best_index = 0u;
    int32_t best = -1;
    for (uint32_t i = 0u; i < g_history_count; ++i) {
        const PenSample *s = &g_history[i];
        uint64_t diff = s->t_ns >= t_ns ? s->t_ns - t_ns : t_ns - s->t_ns;
        if (diff < best_diff) {
            best_diff = diff;
            best_index = i;
            best = s->pressure;
        }
    }
    if (best_diff > PEN_SAMPLE_MAX_AGE_NS) return -1;
    if (best >= 0) g_history[best_index].pressure = -1;
    return best;
}
