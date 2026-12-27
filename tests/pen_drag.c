// Run from an MSVC developer prompt: cl /std:c11 tests\pen_drag.c user32.lib gdi32.lib
#include <stdbool.h>
#include <assert.h>
#include <windows.h>
static POINTER_PEN_INFO sample;
static BOOL mock_base(UINT32 id, POINTER_INFO *out) { *out = sample.pointerInfo; return TRUE; }
static BOOL mock_pen(UINT32 id, POINTER_PEN_INFO *out) { *out = sample; return TRUE; }
static BOOL mock_history(UINT32 id, UINT32 *n, POINTER_PEN_INFO *out) { return FALSE; }
#define GetPointerInfo mock_base
#define ScreenToClient(hwnd, point) TRUE
#define GetPointerPenInfo mock_pen
#define GetPointerPenInfoHistory mock_history
#include "../win/pen_win.c"
void *ui_win_hwnd_for_host(uint64_t host) { return NULL; }
static uint64_t clock_ns;
uint64_t blood_ui_now_ns(void) { return clock_ns; }
float blood_ui_ui_scale(uint64_t host) { return 1; }
uint64_t ui_win_post_wake(uint64_t host) { return 0; }

static void send_sample(UINT msg, bool held, bool touching, int x) {
    sample.pointerInfo.pointerType = PT_PEN;
    sample.pointerInfo.pointerFlags = (held ? POINTER_FLAG_THIRDBUTTON : 0) |
        (touching ? POINTER_FLAG_INCONTACT : 0);
    sample.pointerInfo.ptPixelLocation.x = x;
    pen_handle_pointer(NULL, msg, 1);
}

int main(void) {
    CursorState state = {1,0,0,0,100,100,400,300,24,9,14};
    assert(cursor_shape(state,300,100,false)==MOVE_PAPER);
    assert(cursor_shape(state,200,102,false)==NS);
    assert(cursor_shape(state,498,300,false)==EW);
    assert(cursor_shape(state,102,102,false)==NWSE);
    assert(cursor_shape(state,498,102,false)==NESW);
    assert(cursor_shape(state,498,398,false)==NWSE);
    assert(cursor_shape(state,102,398,false)==NESW);
    assert(cursor_shape(state,500,398,false)==ARROW);
    state.eraser=1;
    assert(cursor_shape(state,300,300,false)==RING);
    state.grab=1;
    assert(cursor_shape(state,102,102,false)==OPEN_HAND);
    assert(cursor_shape(state,300,300,true)==ARROW);
    state.panning=1;
    assert(cursor_shape(state,300,300,true)==FIST);
    state.enabled=0;
    assert(cursor_shape(state,300,300,false)==ARROW);

    send_sample(WM_POINTERUPDATE, true, false, 10);
    send_sample(WM_POINTERUPDATE, true, false, 90);
    send_sample(WM_POINTERUPDATE, false, false, 150);
    assert(g_q_count == 1 && g_queue[0].kind == PEN_KIND_TOGGLE);
    send_sample(WM_POINTERDOWN, false, true, 180);
    send_sample(WM_POINTERUPDATE, false, true, 220);
    send_sample(WM_POINTERUP, false, false, 240);
    assert(g_q_count == 4 && g_queue[1].x == 180 && g_queue[3].kind == PEN_KIND_UP);
    send_sample(WM_POINTERUPDATE, true, false, 250);
    assert(g_q_count == 5 && g_queue[4].kind == PEN_KIND_TOGGLE);
    pen_state_reset();
    sample.penMask = PEN_MASK_PRESSURE;
    send_sample(WM_POINTERDOWN, false, true, 10);
    send_sample(WM_POINTERUPDATE, false, true, 100);
    assert(g_q_count == 0);
    send_sample(WM_POINTERUP, false, false, 120);
    assert(g_q_count == 1 && g_queue[0].kind == PEN_KIND_TOGGLE);
    send_sample(WM_POINTERDOWN, false, true, 160);
    sample.pressure = 200;
    send_sample(WM_POINTERUPDATE, false, true, 190);
    assert(g_q_count == 2 && g_queue[1].kind == PEN_KIND_DOWN && g_queue[1].x == 190);
    return 0;
}
