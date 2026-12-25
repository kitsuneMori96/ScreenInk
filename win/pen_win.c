// Win32 pen pressure + side-button shim for ScreenInk.
//
// `ui` 0.0.22 delivers Win32 mouse messages to `InputEvent` and has no pressure, button or
// device fields. This shim subclasses the overlay window and turns pen `WM_POINTER` input into
// the left-button mouse messages `ui` understands:
//
//   * pen tip contact  -> WM_LBUTTONDOWN / WM_MOUSEMOVE(MK_LBUTTON) / WM_LBUTTONUP
//   * first side button (SECONDBUTTON) -> temporary eraser flag on each synthetic event
//   * second side button (THIRDBUTTON) -> left-button drag used as canvas pan
//
// Pressure samples and event flags are stored together in a timestamped ring buffer. The
// Blood side matches them to `InputEvent.time_ns` (same clock as `blood_ui_now_ns`). Pen
// updates replay coalesced pointer history (`GetPointerPenInfoHistory`) so intermediate points
// and pressure samples are not lost when Windows coalesces messages.
//
// Touch pointers are swallowed so they never get promoted to mouse input (palm rejection);
// other pointer types are passed to the original window procedure untouched.
//
// Keep this file deliberately small: lifecycle + pointer translation + a timestamped ring
// buffer. Domain rules (pressure curves, width smoothing, pan/erase semantics) live in
// `ink.blood` / `app.blood`.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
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

#define PEN_HISTORY_CAP 512u
#define PEN_POINTER_HISTORY_CAP 32u
#define PEN_PRESSURE_MAX 1024
// The promoted mouse event is pushed synchronously by SendMessageW, so its timestamp is only
// microseconds after the sample. A tight window keeps a later real mouse event from picking up
// the last pen pressure/flags.
#define PEN_SAMPLE_MAX_AGE_NS 2000000ull

// Keep in sync with `PEN_EVENT_*` in pen.blood.
#define PEN_EVENT_ERASER 1u
#define PEN_EVENT_PAN 2u

typedef struct PenSample {
    uint64_t t_ns;
    int32_t pressure; // -1 = no pen pressure for this sample, else 0..PEN_PRESSURE_MAX
    uint32_t flags;   // PEN_EVENT_ERASER / PEN_EVENT_PAN at the moment this event was sent
} PenSample;

typedef enum PenPointerResult {
    PEN_PTR_PASS = 0,    // not touch/pen: let the previous window procedure see the message
    PEN_PTR_SWALLOW = 1, // touch/pen handled here: suppress Win32 mouse promotion and duplicates
} PenPointerResult;

static WNDPROC g_prev_proc;
static HWND g_hwnd;
static PenSample g_history[PEN_HISTORY_CAP];
static uint32_t g_history_head;  // next slot to write
static uint32_t g_history_count;

// Pointer gesture state. `g_tip_gesture` and `g_pan_gesture` are mutually exclusive synthetic
// left-button drags: the tip draws/erases, the pan side button moves the canvas viewport.
static bool g_tip_contact;  // pen tip currently touching the digitizer
static bool g_tip_gesture;  // left button down because of pen tip contact
static bool g_pan_gesture;  // left button down because of the pan side button
static bool g_pan_held;     // pan side button currently held
static bool g_eraser_held;  // eraser side button currently held
static bool g_tip_blocked;  // ignore tip until it lifts (pan started while tip was down)

static void pen_history_reset(void) {
    g_history_head = 0u;
    g_history_count = 0u;
    g_tip_contact = false;
    g_tip_gesture = false;
    g_pan_gesture = false;
    g_pan_held = false;
    g_eraser_held = false;
    g_tip_blocked = false;
}

static int32_t pen_clamp(int32_t raw) {
    if (raw < 0) return 0;
    if (raw > PEN_PRESSURE_MAX) return PEN_PRESSURE_MAX;
    return raw;
}

static uint32_t pen_event_flags(void) {
    uint32_t flags = 0u;
    if (g_eraser_held) flags |= PEN_EVENT_ERASER;
    if (g_pan_held) flags |= PEN_EVENT_PAN;
    return flags;
}

static void pen_record(int32_t pressure, uint32_t flags) {
    g_history[g_history_head].t_ns = blood_ui_now_ns();
    g_history[g_history_head].pressure = pressure;
    g_history[g_history_head].flags = flags;
    g_history_head = (g_history_head + 1u) % PEN_HISTORY_CAP;
    if (g_history_count < PEN_HISTORY_CAP) g_history_count++;
}

static POINT pen_client_pt(HWND hwnd, POINT pixel) {
    if (!ScreenToClient(hwnd, &pixel)) {
        pixel.x = 0;
        pixel.y = 0;
    }
    return pixel;
}

// Records the sample that belongs to the next translated mouse message, then delivers it.
static void pen_send_mouse(HWND hwnd, UINT msg, WPARAM wp, POINT client, int32_t pressure) {
    LPARAM lp = MAKELPARAM((int16_t)client.x, (int16_t)client.y);
    pen_record(pressure, pen_event_flags());
    (void)SendMessageW(hwnd, msg, wp, lp);
}

static void pen_begin_tip(HWND hwnd, POINT client, int32_t raw) {
    if (g_tip_gesture || g_pan_gesture) return;
    g_tip_gesture = true;
    pen_send_mouse(hwnd, WM_LBUTTONDOWN, (WPARAM)MK_LBUTTON, client, raw);
}

static void pen_end_tip(HWND hwnd, POINT client) {
    if (!g_tip_gesture) return;
    g_tip_gesture = false;
    pen_send_mouse(hwnd, WM_LBUTTONUP, 0u, client, -1);
}

static void pen_begin_pan(HWND hwnd, POINT client) {
    if (g_pan_gesture || g_tip_gesture) return;
    g_pan_gesture = true;
    pen_send_mouse(hwnd, WM_LBUTTONDOWN, (WPARAM)MK_LBUTTON, client, -1);
}

static void pen_end_pan(HWND hwnd, POINT client) {
    if (!g_pan_gesture) return;
    g_pan_gesture = false;
    pen_send_mouse(hwnd, WM_LBUTTONUP, 0u, client, -1);
}

// Replays the coalesced pointer samples for one WM_POINTERUPDATE, oldest to newest. History is
// returned newest-first by GetPointerPenInfoHistory. For tip gestures only contact samples are
// replayed; pan gestures replay every position (including hover moves while the side button is
// held). Falls back to the current pointer sample if history is unavailable.
static void pen_replay_moves(HWND hwnd, UINT32 pointer_id, bool pan, POINT fallback, int32_t fallback_raw) {
    POINTER_PEN_INFO entries[PEN_POINTER_HISTORY_CAP];
    UINT32 total = PEN_POINTER_HISTORY_CAP;
    memset(entries, 0, sizeof(entries));
    bool sent = false;
    if (GetPointerPenInfoHistory(pointer_id, &total, entries) && total > 0u) {
        UINT32 filled = total < PEN_POINTER_HISTORY_CAP ? total : PEN_POINTER_HISTORY_CAP;
        for (UINT32 k = filled; k > 0u; --k) {
            const POINTER_PEN_INFO *e = &entries[k - 1u];
            POINTER_FLAGS ef = e->pointerInfo.pointerFlags;
            if (pan) {
                if ((ef & POINTER_FLAG_THIRDBUTTON) == 0u) continue;
            } else {
                bool e_contact = (ef & POINTER_FLAG_INCONTACT) != 0u
                    && (e->penFlags & PEN_FLAG_INVERTED) == 0u;
                if (!e_contact) continue;
            }
            int32_t p = -1;
            if (!pan && (e->penMask & PEN_MASK_PRESSURE) != 0u) {
                p = pen_clamp((int32_t)e->pressure);
            }
            POINT c = pen_client_pt(hwnd, e->pointerInfo.ptPixelLocation);
            pen_send_mouse(hwnd, WM_MOUSEMOVE, (WPARAM)MK_LBUTTON, c, p);
            sent = true;
        }
    }
    if (!sent) {
        pen_send_mouse(hwnd, WM_MOUSEMOVE, (WPARAM)MK_LBUTTON, fallback, pan ? -1 : fallback_raw);
    }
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
    bool inverted = (info.penFlags & PEN_FLAG_INVERTED) != 0u;
    // INCONTACT means the pen tip is on the digitizer. Do not also require FIRSTBUTTON: Windows
    // (and synthetic injection) may clear it while a side button is held, even though the tip is
    // still in contact. Touch is already filtered out above.
    bool contact = msg != WM_POINTERUP
        && (flags & POINTER_FLAG_INCONTACT) != 0u
        && !inverted;
    bool second = (flags & POINTER_FLAG_SECONDBUTTON) != 0u;
    bool third = (flags & POINTER_FLAG_THIRDBUTTON) != 0u;
    bool barrel = (info.penFlags & PEN_FLAG_BARREL) != 0u;
    bool pen_eraser_flag = (info.penFlags & PEN_FLAG_ERASER) != 0u;
    // Pan takes precedence if a driver reports both side buttons at once. Older drivers that
    // only set PEN_FLAG_BARREL/PEN_FLAG_ERASER still get the temporary eraser.
    bool pan_now = third;
    bool eraser_now = (second && !third) || (!second && !third && (barrel || pen_eraser_flag));
    bool has_pressure = (info.penMask & PEN_MASK_PRESSURE) != 0u;
    int32_t raw = has_pressure ? pen_clamp((int32_t)info.pressure) : -1;

    POINT client = pen_client_pt(hwnd, info.pointerInfo.ptPixelLocation);

    bool pan_down = pan_now && !g_pan_held;
    bool pan_up = !pan_now && g_pan_held;
    bool eraser_changed = eraser_now != g_eraser_held;
    g_pan_held = pan_now;
    g_eraser_held = eraser_now;
    g_tip_contact = contact;
    if (!contact) g_tip_blocked = false;

    if (pan_down) {
        if (g_tip_gesture) pen_end_tip(hwnd, client);
        if (contact) g_tip_blocked = true;
        if (!g_pan_gesture) pen_begin_pan(hwnd, client);
    } else if (pan_up) {
        if (g_pan_gesture) pen_end_pan(hwnd, client);
        if (contact) g_tip_blocked = true;
    }

    if (eraser_changed && g_tip_gesture && !g_pan_held) {
        // Restart the tip gesture so the app switches cleanly between pen and temporary eraser
        // even if the side button is pressed while the tip is already drawing.
        pen_end_tip(hwnd, client);
        if (contact && !g_tip_blocked) pen_begin_tip(hwnd, client, raw);
    }

    if (msg == WM_POINTERDOWN) {
        if (contact && !g_tip_blocked && !g_pan_held && !g_tip_gesture && !g_pan_gesture) {
            pen_begin_tip(hwnd, client, raw);
        } else if (!contact && !g_tip_gesture && !g_pan_gesture) {
            // Side-button press while hovering: deliver the updated flags without drawing.
            pen_send_mouse(hwnd, WM_MOUSEMOVE, 0u, client, -1);
        }
        return PEN_PTR_SWALLOW;
    }

    if (msg == WM_POINTERUPDATE) {
        if (g_pan_gesture && g_pan_held) {
            // On the frame where the pan button went down, the Down event already anchored the
            // pan at the current position; replaying earlier coalesced samples would jump back.
            if (!pan_down) pen_replay_moves(hwnd, pointer_id, true, client, -1);
        } else if (g_tip_gesture) {
            if (contact && !g_pan_held) {
                // A restarted tip gesture (side-button state changed) starts at the current point;
                // do not replay pre-restart coalesced samples into the new stroke.
                if (!eraser_changed) pen_replay_moves(hwnd, pointer_id, false, client, raw);
            } else {
                // Contact ended without WM_POINTERUP; close the gesture so ui does not stay captured.
                pen_end_tip(hwnd, client);
            }
        } else if (!g_pan_held && !g_tip_blocked && !contact) {
            // Hover: keep toolbar feedback alive, but do not leak a previous pen pressure.
            pen_send_mouse(hwnd, WM_MOUSEMOVE, 0u, client, -1);
        }
        return PEN_PTR_SWALLOW;
    }

    if (msg == WM_POINTERUP) {
        if (g_tip_gesture) pen_end_tip(hwnd, client);
        if (g_pan_gesture) pen_end_pan(hwnd, client);
        g_tip_blocked = false;
        g_tip_contact = false;
        // Let the app observe the released state (temporary eraser / pan clearing).
        pen_send_mouse(hwnd, WM_MOUSEMOVE, 0u, client, -1);
        return PEN_PTR_SWALLOW;
    }

    return PEN_PTR_PASS;
}

static LRESULT CALLBACK pen_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP) {
        if (pen_handle_pointer(hwnd, msg, wp) == PEN_PTR_SWALLOW) return 0;
    }
    // Windows sometimes posts a synthetic mouse move at the physical cursor while a pen is in
    // contact or a synthetic gesture is active. It has no left button and is not one of our
    // translated messages; letting it through would make `ui` deliver a hover `Move` that
    // extends the active pen stroke or cancels pointer capture.
    if (msg == WM_MOUSEMOVE && (g_tip_contact || g_tip_gesture || g_pan_gesture) && (wp & MK_LBUTTON) == 0u) {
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
// pressure sample is consumed so a later real mouse event cannot reuse it.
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

// Side-button flags for the translated pointer message closest to `t_ns` (or 0 when none is
// close enough). Flags are not consumed: pressure_at and flags_at are both queried for the
// same event timestamp.
int32_t screenink_pen_flags_at(uint64_t t_ns) {
    if (g_history_count == 0u) return 0;
    uint64_t best_diff = UINT64_MAX;
    uint32_t best_index = 0u;
    for (uint32_t i = 0u; i < g_history_count; ++i) {
        const PenSample *s = &g_history[i];
        uint64_t diff = s->t_ns >= t_ns ? s->t_ns - t_ns : t_ns - s->t_ns;
        if (diff < best_diff) {
            best_diff = diff;
            best_index = i;
        }
    }
    if (best_diff > PEN_SAMPLE_MAX_AGE_NS) return 0;
    return (int32_t)g_history[best_index].flags;
}
