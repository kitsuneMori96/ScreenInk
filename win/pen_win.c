// Win32 pen pressure + side-button shim for ScreenInk.
//
// `ui` 0.0.22 delivers Win32 mouse messages to `InputEvent` and has no pressure, button or
// device fields, and its inbox coalesces consecutive moves. This shim therefore subclasses the
// overlay window and turns pen `WM_POINTER` input into a structured, lossless event queue that
// the Blood main loop drains once per frame:
//
//   * pen tip contact       -> queue DOWN / MOVE / UP with raw pressure and timestamp per sample
//   * first side button     -> ERASER flag (PEN_FLAG_BARREL / SECONDBUTTON / PEN_FLAG_ERASER)
//   * second side button    -> second Gaomon pens report this as a tip contact whose pressure
//                              stays exactly 0 while held. Zero-pressure contact is buffered
//                              briefly: a later pressure rise replays it as a real stroke, while
//                              an 80ms hold that moves >= 6 logical px is promoted to a canvas
//                              pan (anchor at the initial contact). Drivers exposing
//                              THIRDBUTTON require tip contact for each drag.
//
// Contacts that begin inside the HUD capsule are forwarded to `ui` as ordinary left-button mouse
// messages so toolbar buttons keep working; ink/pan gestures never enter the `ui` inbox, which
// avoids move coalescing and per-event probe draws. Hover moves are forwarded only while the
// pen is over the HUD (plus one extra move when leaving it) so hover feedback stays alive.
//
// Coalesced pointer history (`GetPointerPenInfoHistory`) is replayed oldest-to-newest into the
// queue so intermediate samples and their pressure values are preserved. Pointer samples carry
// their own QPC-derived timestamps; the Blood side no longer matches pressure by timestamp.
// Touch pointers are swallowed so they never get promoted to mouse input (palm rejection);
// other pointer types are passed to the original window procedure untouched.
//
// Keep this file deliberately small: lifecycle + pointer translation + structured event queue.
// Domain rules (pressure curves, width smoothing, pan/erase semantics) live in `ink.blood` /
// `app.blood`.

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

// Defined by the `ui` package's Win32 shell: logical -> pixel conversion factor and runner wake.
extern float blood_ui_ui_scale(uint64_t host);
extern uint64_t ui_win_post_wake(uint64_t host);

#define PEN_POINTER_HISTORY_CAP 32u
#define PEN_PRESSURE_MAX 1024

// Keep in sync with `PEN_EVENT_*` in pen.blood.
#define PEN_EVENT_ERASER 1u
#define PEN_EVENT_PAN 2u

// Keep in sync with `PEN_KIND_*` in pen.blood.
#define PEN_KIND_DOWN 1
#define PEN_KIND_MOVE 2
#define PEN_KIND_UP 3

// Zero-pressure contact classification (see header). Real tip contacts report pressure on a
// nearby pointer sample, while the second side button keeps pressure at 0 for its whole click
// or held drag. Waiting `PEN_PAN_ZERO_PRESSURE_NS` and then requiring a small drag distance
// separates pan from a click and avoids nudging the canvas on button taps.
#define PEN_PAN_ZERO_PRESSURE_NS 80000000ull
#define PEN_PAN_START_DISTANCE 6.0f
// Pending points are only buffered until classification (80ms at ~300Hz is ~24 samples).
#define PEN_PENDING_CAP 64u
// Lossless event queue drained by the Blood main loop once per frame.
#define PEN_QUEUE_CAP 512u

typedef struct PenPendingPoint {
    float x;
    float y;
    uint64_t t_ns;
    int32_t raw; // -1 when the sample has no pressure, else 0..PEN_PRESSURE_MAX
    uint32_t flags;
} PenPendingPoint;

typedef struct PenEvent {
    uint8_t kind; // PEN_KIND_DOWN / MOVE / UP
    uint32_t flags;
    int32_t raw; // -1 = no pressure sample
    float x;     // logical screen coordinates (same space as `ui.InputEvent`)
    float y;
    uint64_t t_ns;
} PenEvent;

typedef enum PenGesture {
    PEN_G_NONE = 0,
    PEN_G_INK = 1,
    PEN_G_PAN = 2,
    PEN_G_UI = 3,
} PenGesture;

static WNDPROC g_prev_proc;
static HWND g_hwnd;
static uint64_t g_host;

// Queue shared with the Blood main loop (single UI thread: producer in the window procedure,
// consumer in the outer runner loop).
static PenEvent g_queue[PEN_QUEUE_CAP];
static uint32_t g_q_head;
static uint32_t g_q_tail;
static uint32_t g_q_count;
static bool g_wake_dirty;

// HUD hit rectangle in logical screen coordinates; zero area disables toolbar forwarding.
static float g_hud_x0;
static float g_hud_y0;
static float g_hud_x1;
static float g_hud_y1;

// Pointer gesture state.
static PenGesture g_gesture;
static uint32_t g_gesture_flags;     // eraser flag at the start of an ink gesture
static bool g_gesture_pan_contact;   // current pan came from zero-pressure contact
static bool g_third_held;            // driver-exposed THIRDBUTTON pan button
static bool g_eraser_held;           // eraser side button currently held
static bool g_tip_contact;           // pen tip currently touching the digitizer
static bool g_block_tip;             // ignore tip contact until it lifts (pan started while down)
static bool g_hover_in_hud;          // last forwarded hover position was inside the HUD

// Contacts whose pressure is still exactly 0 are buffered until pressure rises (genuine tip)
// or the zero-pressure hold + drag threshold promotes them to a pan.
static bool g_pending;
static uint64_t g_pending_since_ns;
static PenPendingPoint g_pending_pts[PEN_PENDING_CAP];
static uint32_t g_pending_count;

static uint64_t g_qpc_freq;

static void pen_queue_reset(void) {
    g_q_head = 0u;
    g_q_tail = 0u;
    g_q_count = 0u;
    g_wake_dirty = false;
}

static void pen_pending_clear(void) {
    g_pending = false;
    g_pending_since_ns = 0u;
    g_pending_count = 0u;
}

static void pen_state_reset(void) {
    pen_queue_reset();
    g_gesture = PEN_G_NONE;
    g_gesture_flags = 0u;
    g_gesture_pan_contact = false;
    g_third_held = false;
    g_eraser_held = false;
    g_tip_contact = false;
    g_block_tip = false;
    g_hover_in_hud = false;
    pen_pending_clear();
}

static int32_t pen_clamp(int32_t raw) {
    if (raw < 0) return 0;
    if (raw > PEN_PRESSURE_MAX) return PEN_PRESSURE_MAX;
    return raw;
}

static float pen_ui_scale(void) {
    float backing = 1.0f;
    if (g_hwnd != NULL) {
        UINT dpi = GetDpiForWindow(g_hwnd);
        if (dpi >= 48u) backing = (float)dpi / 96.0f;
    }
    float us = g_host != 0ULL ? blood_ui_ui_scale(g_host) : 1.0f;
    if (!(us > 0.0f)) us = 1.0f;
    float es = backing * us;
    return es < 0.5f ? 0.5f : es;
}

static POINT pen_client_pt(HWND hwnd, POINT screen) {
    if (!ScreenToClient(hwnd, &screen)) {
        screen.x = 0;
        screen.y = 0;
    }
    return screen;
}

static void pen_logical_from_client(POINT client, float *out_x, float *out_y) {
    float es = pen_ui_scale();
    *out_x = (float)client.x / es;
    *out_y = (float)client.y / es;
}

static bool pen_in_hud(float lx, float ly) {
    return g_hud_x1 > g_hud_x0 && g_hud_y1 > g_hud_y0
        && lx >= g_hud_x0 && lx <= g_hud_x1
        && ly >= g_hud_y0 && ly <= g_hud_y1;
}

static uint64_t pen_qpc_frequency(void) {
    if (g_qpc_freq == 0ULL) {
        LARGE_INTEGER freq;
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
            g_qpc_freq = (uint64_t)freq.QuadPart;
        } else {
            g_qpc_freq = 1ULL;
        }
    }
    return g_qpc_freq;
}

// Converts a history sample's QPC timestamp into the same monotonic nanosecond domain as
// `blood_ui_now_ns()`, relative to the current sample.
static uint64_t pen_history_time_ns(uint64_t sample_perf, uint64_t now_perf, uint64_t now_ns) {
    if (sample_perf == 0ULL || now_perf == 0ULL || sample_perf >= now_perf) return now_ns;
    uint64_t delta = now_perf - sample_perf;
    uint64_t freq = pen_qpc_frequency();
    uint64_t ns = (delta / freq) * 1000000000ull + ((delta % freq) * 1000000000ull) / freq;
    return ns >= now_ns ? 0ULL : now_ns - ns;
}

static void pen_queue_push(uint8_t kind, float x, float y, uint64_t t_ns, int32_t raw, uint32_t flags) {
    if (g_q_count == PEN_QUEUE_CAP) {
        // Keep the newest samples; a stalled consumer should not freeze the pen.
        g_q_head = (g_q_head + 1u) % PEN_QUEUE_CAP;
        g_q_count--;
    }
    PenEvent *e = &g_queue[g_q_tail];
    e->kind = kind;
    e->flags = flags;
    e->raw = raw;
    e->x = x;
    e->y = y;
    e->t_ns = t_ns;
    g_q_tail = (g_q_tail + 1u) % PEN_QUEUE_CAP;
    g_q_count++;
    g_wake_dirty = true;
}

static void pen_flush_wake(void) {
    if (!g_wake_dirty) return;
    g_wake_dirty = false;
    if (g_host != 0ULL) (void)ui_win_post_wake(g_host);
}

static void pen_pending_add(float lx, float ly, uint64_t t_ns, int32_t raw, uint32_t flags) {
    PenPendingPoint *p;
    if (g_pending_count < PEN_PENDING_CAP) {
        p = &g_pending_pts[g_pending_count];
        g_pending_count++;
    } else {
        // Buffer is only meant to span the 80ms classification window; keep the latest point.
        p = &g_pending_pts[PEN_PENDING_CAP - 1u];
    }
    p->x = lx;
    p->y = ly;
    p->t_ns = t_ns;
    p->raw = raw;
    p->flags = flags;
}

static void pen_queue_move(float lx, float ly, uint64_t t_ns, int32_t raw, uint32_t flags) {
    pen_queue_push(PEN_KIND_MOVE, lx, ly, t_ns, raw, flags);
}

static void pen_begin_ink(float lx, float ly, uint64_t t_ns, int32_t raw, uint32_t flags) {
    g_gesture = PEN_G_INK;
    g_gesture_flags = flags & PEN_EVENT_ERASER;
    pen_queue_push(PEN_KIND_DOWN, lx, ly, t_ns, raw, g_gesture_flags);
}

static void pen_begin_pan(float lx, float ly, uint64_t t_ns, bool from_contact) {
    g_gesture = PEN_G_PAN;
    g_gesture_flags = PEN_EVENT_PAN;
    g_gesture_pan_contact = from_contact;
    pen_queue_push(PEN_KIND_DOWN, lx, ly, t_ns, -1, PEN_EVENT_PAN);
}

static void pen_end_gesture(float lx, float ly, uint64_t t_ns) {
    if (g_gesture == PEN_G_INK || g_gesture == PEN_G_PAN) {
        pen_queue_push(PEN_KIND_UP, lx, ly, t_ns, -1, 0u);
    }
    g_gesture = PEN_G_NONE;
    g_gesture_flags = 0u;
    g_gesture_pan_contact = false;
}

// Replays the buffered zero-pressure contact as a real ink stroke (pressure rose in time).
static void pen_pending_promote_ink(void) {
    if (g_pending_count == 0u) {
        pen_pending_clear();
        return;
    }
    g_pending = false;
    PenPendingPoint *first = &g_pending_pts[0];
    g_gesture = PEN_G_INK;
    g_gesture_flags = first->flags & PEN_EVENT_ERASER;
    g_gesture_pan_contact = false;
    uint32_t i = 0u;
    while (i < g_pending_count) {
        PenPendingPoint *p = &g_pending_pts[i];
        if (i == 0u) {
            pen_queue_push(PEN_KIND_DOWN, p->x, p->y, p->t_ns, p->raw, p->flags);
        } else {
            pen_queue_push(PEN_KIND_MOVE, p->x, p->y, p->t_ns, p->raw, p->flags);
        }
        g_gesture_flags = p->flags & PEN_EVENT_ERASER;
        i++;
    }
    pen_pending_clear();
}

static bool pen_pending_should_pan(float lx, float ly, uint64_t t_ns) {
    if (!g_pending || g_pending_count == 0u) return false;
    if (t_ns < g_pending_since_ns) return false;
    if (t_ns - g_pending_since_ns < PEN_PAN_ZERO_PRESSURE_NS) return false;
    const PenPendingPoint *anchor = &g_pending_pts[0];
    float dx = lx - anchor->x;
    float dy = ly - anchor->y;
    return dx * dx + dy * dy >= PEN_PAN_START_DISTANCE * PEN_PAN_START_DISTANCE;
}

// Replays the buffered zero-pressure contact as a canvas pan (held long enough and dragged).
static void pen_pending_promote_pan(void) {
    if (g_pending_count == 0u) {
        pen_pending_clear();
        return;
    }
    g_pending = false;
    g_gesture = PEN_G_PAN;
    g_gesture_flags = PEN_EVENT_PAN;
    g_gesture_pan_contact = true;
    uint32_t i = 0u;
    while (i < g_pending_count) {
        PenPendingPoint *p = &g_pending_pts[i];
        if (i == 0u) {
            pen_queue_push(PEN_KIND_DOWN, p->x, p->y, p->t_ns, -1, PEN_EVENT_PAN);
        } else {
            pen_queue_push(PEN_KIND_MOVE, p->x, p->y, p->t_ns, -1, PEN_EVENT_PAN);
        }
        i++;
    }
    pen_pending_clear();
}

static void pen_send_mouse(HWND hwnd, UINT msg, WPARAM wp, POINT client) {
    LPARAM lp = MAKELPARAM((int16_t)client.x, (int16_t)client.y);
    (void)SendMessageW(hwnd, msg, wp, lp);
}

static void pen_begin_ui(HWND hwnd, POINT client) {
    g_gesture = PEN_G_UI;
    g_hover_in_hud = true;
    pen_send_mouse(hwnd, WM_LBUTTONDOWN, (WPARAM)MK_LBUTTON, client);
}

static void pen_move_ui(HWND hwnd, POINT client) {
    if (g_gesture == PEN_G_UI) {
        pen_send_mouse(hwnd, WM_MOUSEMOVE, (WPARAM)MK_LBUTTON, client);
    }
}

static void pen_end_ui(HWND hwnd, POINT client) {
    if (g_gesture != PEN_G_UI) return;
    g_gesture = PEN_G_NONE;
    g_gesture_flags = 0u;
    pen_send_mouse(hwnd, WM_LBUTTONUP, 0u, client);
}

static void pen_hover_ui(HWND hwnd, POINT client, float lx, float ly) {
    bool in_hud = pen_in_hud(lx, ly);
    if (in_hud || g_hover_in_hud) {
        pen_send_mouse(hwnd, WM_MOUSEMOVE, 0u, client);
    }
    g_hover_in_hud = in_hud;
}

// Extracts raw pressure from a POINTER_PEN_INFO sample (-1 when the sample carries no pressure).
static int32_t pen_sample_raw(const POINTER_PEN_INFO *e) {
    if ((e->penMask & PEN_MASK_PRESSURE) == 0u) return -1;
    return pen_clamp((int32_t)e->pressure);
}

static bool pen_sample_contact(const POINTER_PEN_INFO *e) {
    POINTER_FLAGS f = e->pointerInfo.pointerFlags;
    return (f & POINTER_FLAG_INCONTACT) != 0u && (e->penFlags & PEN_FLAG_INVERTED) == 0u;
}

static bool pen_sample_third(const POINTER_PEN_INFO *e) {
    return (e->pointerInfo.pointerFlags & POINTER_FLAG_THIRDBUTTON) != 0u;
}

static void pen_process_contact_sample(
    const POINTER_PEN_INFO *e,
    HWND hwnd,
    uint64_t now_perf,
    uint64_t now_ns,
    uint32_t flags_now,
    uint32_t *count
) {
    bool contact = pen_sample_contact(e);
    POINT screen = e->pointerInfo.ptPixelLocation;
    POINT client = pen_client_pt(hwnd, screen);
    float lx;
    float ly;
    pen_logical_from_client(client, &lx, &ly);
    uint64_t t_ns = pen_history_time_ns((uint64_t)e->pointerInfo.PerformanceCount, now_perf, now_ns);
    int32_t raw = pen_sample_raw(e);
    bool third = pen_sample_third(e);

    if (g_pending) {
        // The outer handler already confirmed the current sample is in contact; older hover
        // history entries are skipped instead of ending the pending contact.
        if (!contact) return;
        pen_pending_add(lx, ly, t_ns, raw, flags_now);
        if (raw > 0) {
            pen_pending_promote_ink();
        } else if (pen_pending_should_pan(lx, ly, t_ns)) {
            pen_pending_promote_pan();
        }
        *count += 1u;
        return;
    }

    if (g_gesture == PEN_G_INK) {
        if (!contact) return;
        pen_queue_move(lx, ly, t_ns, raw, g_gesture_flags);
        *count += 1u;
        return;
    }

    if (g_gesture == PEN_G_PAN) {
        if (g_gesture_pan_contact) {
            if (!contact) return;
            pen_queue_move(lx, ly, t_ns, -1, PEN_EVENT_PAN);
            *count += 1u;
        } else if (third && contact) {
            pen_queue_move(lx, ly, t_ns, -1, PEN_EVENT_PAN);
            *count += 1u;
        }
    }
}

static uint32_t pen_replay_history(
    HWND hwnd,
    UINT32 pointer_id,
    uint64_t now_perf,
    uint64_t now_ns,
    uint32_t flags_now
) {
    POINTER_PEN_INFO entries[PEN_POINTER_HISTORY_CAP];
    UINT32 total = PEN_POINTER_HISTORY_CAP;
    memset(entries, 0, sizeof(entries));
    uint32_t count = 0u;
    if (GetPointerPenInfoHistory(pointer_id, &total, entries) && total > 0u) {
        UINT32 filled = total < PEN_POINTER_HISTORY_CAP ? total : PEN_POINTER_HISTORY_CAP;
        // History is newest-first; feed oldest-to-newest so strokes stay in order.
        for (UINT32 k = filled; k > 0u; --k) {
            pen_process_contact_sample(&entries[k - 1u], hwnd, now_perf, now_ns, flags_now, &count);
        }
    }
    return count;
}

// Interprets pointer messages for pens. Touch is swallowed so it never gets promoted to mouse
// input (palm rejection); other pointer types pass through to the wrapped window procedure.
static int32_t pen_handle_pointer(HWND hwnd, UINT msg, WPARAM wp) {
    UINT32 pointer_id = (UINT32)(wp & 0xFFFFu);
    POINTER_INFO base;
    memset(&base, 0, sizeof(base));
    if (!GetPointerInfo(pointer_id, &base)) return 0; // defensively swallow
    if (base.pointerType == PT_TOUCH) return 1;
    if (base.pointerType != PT_PEN) return 0;

    POINTER_PEN_INFO info;
    memset(&info, 0, sizeof(info));
    info.pointerInfo = base;
    if (!GetPointerPenInfo(pointer_id, &info)) {
        info.penMask = 0;
        info.pressure = 0u;
    }

    POINTER_FLAGS pf = info.pointerInfo.pointerFlags;
    bool inverted = (info.penFlags & PEN_FLAG_INVERTED) != 0u;
    bool contact = msg != WM_POINTERUP
        && (pf & POINTER_FLAG_INCONTACT) != 0u
        && !inverted;
    bool second = (pf & POINTER_FLAG_SECONDBUTTON) != 0u;
    bool third = (pf & POINTER_FLAG_THIRDBUTTON) != 0u;
    bool barrel = (info.penFlags & PEN_FLAG_BARREL) != 0u;
    bool pen_eraser_flag = (info.penFlags & PEN_FLAG_ERASER) != 0u;
    bool has_pressure = (info.penMask & PEN_MASK_PRESSURE) != 0u;
    int32_t raw = has_pressure ? pen_clamp((int32_t)info.pressure) : -1;
    bool eraser_now = (second && !third) || (!second && !third && (barrel || pen_eraser_flag));
    uint32_t eraser_flag = eraser_now ? PEN_EVENT_ERASER : 0u;

    POINT client = pen_client_pt(hwnd, info.pointerInfo.ptPixelLocation);
    float lx;
    float ly;
    pen_logical_from_client(client, &lx, &ly);
    uint64_t now_ns = blood_ui_now_ns();
    uint64_t now_perf = 0u;
    LARGE_INTEGER qc;
    if (QueryPerformanceCounter(&qc)) now_perf = (uint64_t)qc.QuadPart;

    bool old_eraser = g_eraser_held;
    bool eraser_changed = eraser_now != old_eraser;
    g_eraser_held = eraser_now;
    g_tip_contact = contact;
    if (!contact) g_block_tip = false;

    bool pan_down = third && !g_third_held;
    bool pan_up = !third && g_third_held;
    g_third_held = third;

    if (pan_down) {
        if (g_gesture == PEN_G_INK || g_gesture == PEN_G_PAN) pen_end_gesture(lx, ly, now_ns);
        if (g_gesture == PEN_G_UI) pen_end_ui(hwnd, client);
        pen_pending_clear();
    } else if (pan_up) {
        if (g_gesture == PEN_G_PAN && !g_gesture_pan_contact) pen_end_gesture(lx, ly, now_ns);
        if (contact) g_block_tip = true;
    }

    // A held button arms the grab tool. Each touch gets a fresh anchor, even if the
    // driver only reports UPDATE when contact resumes. Never replay pre-touch samples.
    if (third && !contact && g_gesture == PEN_G_PAN) {
        pen_end_gesture(lx, ly, now_ns);
    }
    if (third && msg != WM_POINTERUP) {
        if (!contact) return 1;
        if (g_gesture == PEN_G_NONE) {
            pen_begin_pan(lx, ly, now_ns, false);
            return 1;
        }
    }
    if (g_block_tip) return 1;

    bool restarted = false;
    if (msg != WM_POINTERDOWN && eraser_changed && g_gesture == PEN_G_INK && contact && !third) {
        pen_end_gesture(lx, ly, now_ns);
        if (!g_block_tip) {
            pen_begin_ink(lx, ly, now_ns, raw, eraser_flag);
            restarted = true;
        }
    }

    if (msg == WM_POINTERDOWN) {
        if (g_gesture == PEN_G_NONE && !g_pending) {
            if (contact && !g_block_tip) {
                if (pen_in_hud(lx, ly)) {
                    pen_begin_ui(hwnd, client);
                } else if (has_pressure && raw == 0 && !eraser_now) {
                    g_pending = true;
                    g_pending_since_ns = now_ns;
                    g_pending_count = 0u;
                    pen_pending_add(lx, ly, now_ns, raw, eraser_flag);
                } else {
                    pen_begin_ink(lx, ly, now_ns, raw, eraser_flag);
                }
            } else if (!contact) {
                if (eraser_changed) {
                    pen_queue_move(lx, ly, now_ns, -1, eraser_flag);
                }
                pen_hover_ui(hwnd, client, lx, ly);
            }
        }
        return 1;
    }

    if (msg == WM_POINTERUPDATE) {
        if (pan_down || pan_up) {
            // The pan Down/Up was anchored at the current point; replaying coalesced samples
            // from before the button transition would jump the canvas.
            return 1;
        }
        if (g_gesture == PEN_G_UI) {
            if (contact) {
                pen_move_ui(hwnd, client);
            } else {
                pen_end_ui(hwnd, client);
            }
            return 1;
        }

        if (restarted) {
            return 1;
        }

        if (!contact && !third) {
            if (g_pending) {
                pen_pending_clear();
            } else if (g_gesture == PEN_G_INK) {
                pen_end_gesture(lx, ly, now_ns);
            } else if (g_gesture == PEN_G_PAN && g_gesture_pan_contact) {
                pen_end_gesture(lx, ly, now_ns);
            }
            if (g_gesture == PEN_G_NONE && !g_pending) {
                if (eraser_changed) {
                    pen_queue_move(lx, ly, now_ns, -1, eraser_flag);
                }
                pen_hover_ui(hwnd, client, lx, ly);
            }
            return 1;
        }

        if (g_gesture == PEN_G_NONE && !g_pending) {
            // Contact observed without a preceding WM_POINTERDOWN (e.g. missed down message).
            if (pen_in_hud(lx, ly) && !third) {
                pen_begin_ui(hwnd, client);
            } else if (has_pressure && raw == 0 && !eraser_now && !third) {
                g_pending = true;
                g_pending_since_ns = now_ns;
                g_pending_count = 0u;
                pen_pending_add(lx, ly, now_ns, raw, eraser_flag);
            } else if (contact && !g_block_tip && !third) {
                pen_begin_ink(lx, ly, now_ns, raw, eraser_flag);
            }
            if (g_gesture == PEN_G_NONE && !g_pending) return 1;
        }

        uint32_t replayed = pen_replay_history(hwnd, pointer_id, now_perf, now_ns, eraser_flag);
        if (replayed == 0u || g_pending) {
            // History unavailable, filtered out, or still zero-pressure: feed the current sample
            // so a pressure rise that arrived after the history batch still promotes the stroke
            // (and a zero-pressure drag still reaches the pan threshold on time).
            POINTER_PEN_INFO fallback;
            memset(&fallback, 0, sizeof(fallback));
            fallback.pointerInfo = base;
            fallback.penFlags = info.penFlags;
            fallback.penMask = info.penMask;
            fallback.pressure = info.pressure;
            fallback.pointerInfo.PerformanceCount = now_perf;
            uint32_t one = 0u;
            if (g_pending || g_gesture == PEN_G_INK || (g_gesture == PEN_G_PAN)) {
                pen_process_contact_sample(&fallback, hwnd, now_perf, now_ns, eraser_flag, &one);
            }
        }
        return 1;
    }

    if (msg == WM_POINTERUP) {
        bool was_ui = g_gesture == PEN_G_UI;
        bool release_eraser = old_eraser || eraser_now
            || (g_gesture == PEN_G_INK && (g_gesture_flags & PEN_EVENT_ERASER) != 0u);
        if (was_ui) {
            pen_end_ui(hwnd, client);
        } else {
            if (g_pending) pen_pending_clear();
            if (g_gesture == PEN_G_INK || g_gesture == PEN_G_PAN) {
                pen_end_gesture(lx, ly, now_ns);
            }
            // Only a released eraser side button needs an extra move to clear the temporary
            // eraser; a plain tap/click must not enqueue an empty move that forces a redraw.
            if (release_eraser) {
                pen_queue_move(lx, ly, now_ns, -1, eraser_flag);
            }
        }
        g_block_tip = false;
        g_tip_contact = false;
        g_gesture_pan_contact = false;
        return 1;
    }

    return 0;
}

static LRESULT CALLBACK pen_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP) {
        int32_t result = pen_handle_pointer(hwnd, msg, wp);
        pen_flush_wake();
        if (result != 0) return 0;
    }
    // Windows sometimes posts a synthetic mouse move at the physical cursor while a pen is in
    // contact or a synthetic gesture is active. It has no left button and is not one of our
    // forwarded HUD moves; letting it through would make `ui` deliver a hover `Move`.
    if (msg == WM_MOUSEMOVE && (g_tip_contact || g_gesture != PEN_G_NONE) && (wp & MK_LBUTTON) == 0u) {
        return 0;
    }

    WNDPROC prev = g_prev_proc;
    if (prev != NULL) {
        LRESULT result = CallWindowProcW(prev, hwnd, msg, wp, lp);
        if (msg == WM_NCDESTROY && hwnd == g_hwnd) {
            g_prev_proc = NULL;
            g_hwnd = NULL;
            pen_state_reset();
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
    if (hwnd == g_hwnd && g_prev_proc != NULL) {
        g_host = host;
        return 1;
    }

    // Switching overlay modes destroys the old HWND. If it is still alive, restore its
    // procedure before moving the subclass to the new window.
    if (g_hwnd != NULL && g_prev_proc != NULL && IsWindow(g_hwnd)) {
        (void)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)g_prev_proc);
    }
    g_hwnd = NULL;
    g_prev_proc = NULL;
    g_host = host;
    pen_state_reset();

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
    g_host = 0ULL;
    pen_state_reset();
}

// Logical screen-space hit rectangle of the visible HUD capsule; zero area disables HUD
// forwarding (used in pass-through mode).
void screenink_pen_set_hud_rect(float x0, float y0, float x1, float y1) {
    g_hud_x0 = x0;
    g_hud_y0 = y0;
    g_hud_x1 = x1;
    g_hud_y1 = y1;
}

// --- Queue accessors for the Blood main loop ------------------------------------------------

uint32_t screenink_pen_queue_len(void) {
    return g_q_count;
}

static const PenEvent *pen_queue_at(uint32_t index) {
    if (index >= g_q_count) return NULL;
    return &g_queue[(g_q_head + index) % PEN_QUEUE_CAP];
}

int32_t screenink_pen_queue_kind(uint32_t index) {
    const PenEvent *e = pen_queue_at(index);
    return e != NULL ? (int32_t)e->kind : 0;
}

uint64_t screenink_pen_queue_time(uint32_t index) {
    const PenEvent *e = pen_queue_at(index);
    return e != NULL ? e->t_ns : 0ULL;
}

float screenink_pen_queue_x(uint32_t index) {
    const PenEvent *e = pen_queue_at(index);
    return e != NULL ? e->x : 0.0f;
}

float screenink_pen_queue_y(uint32_t index) {
    const PenEvent *e = pen_queue_at(index);
    return e != NULL ? e->y : 0.0f;
}

int32_t screenink_pen_queue_pressure(uint32_t index) {
    const PenEvent *e = pen_queue_at(index);
    return e != NULL ? e->raw : -1;
}

int32_t screenink_pen_queue_flags(uint32_t index) {
    const PenEvent *e = pen_queue_at(index);
    return e != NULL ? (int32_t)e->flags : 0;
}

void screenink_pen_queue_consume(uint32_t count) {
    if (count >= g_q_count) {
        g_q_head = g_q_tail;
        g_q_count = 0u;
        return;
    }
    g_q_head = (g_q_head + count) % PEN_QUEUE_CAP;
    g_q_count -= count;
}
