// Win32 notification-area (system tray) shim for ScreenInk.
//
// The overlay window is invisible in pass-through mode and lives under `ui`, so without a tray
// icon the user has no visible sign that ScreenInk is running or that it exited. This shim owns
// a small hidden top-level window that:
//
//   * adds a notification-area icon before the renderer starts;
//   * toggles drawing/pass-through on left click (`WM_TRAY_CALLBACK`), and exposes a right-click
//     menu with "writing mode (Alt+Z)" and "exit ScreenInk";
//   * queues toggle/quit commands and calls `ui_win_post_wake` so the Blood main loop drains them
//     on the next outer turn (menu commands are returned directly via `TPM_RETURNCMD`);
//   * shows short nonactivating status hints, and re-adds the icon after
//     an Explorer restart (`TaskbarCreated`).
//
// Keep this file limited to the tray lifecycle / menu / event queue; app state transitions stay
// in `App.handle` and the main loop.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <stdint.h>
#include <string.h>
#include "osd_win.h"

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`); wakes the runner poll loop.
extern uint64_t ui_win_post_wake(uint64_t host);

#define SCREENINK_ICON_ID 101
#define TRAY_UID 1u
#define TRAY_CALLBACK_MESSAGE (WM_APP + 0x51u)
#define TRAY_MENU_TOGGLE 1u
#define TRAY_MENU_QUIT 2u
#define TRAY_MENU_RETRY 3u
#define TRAY_EVENT_RETRY 3
#define TRAY_EVENT_NONE 0
#define TRAY_EVENT_TOGGLE 1
#define TRAY_EVENT_QUIT 2
#define TRAY_QUEUE_CAP 16u
#define TRAY_HANDOFF (WM_APP + 0x52u)
#define TRAY_READY (WM_APP + 0x53u)
#define TRAY_STATE (WM_APP + 0x54u)
#define TRAY_STOP (WM_APP + 0x55u)
static HANDLE thread, started;
static SRWLOCK queue_lock = SRWLOCK_INIT;
static bool ready, early_key, stopping;

static const wchar_t TRAY_CLASS_NAME[] = L"ScreenInkTrayWindowClass";
static const wchar_t TRAY_WINDOW_TITLE[] = L"ScreenInk Tray";

static HWND g_hwnd;
static uint64_t g_host;
static HICON g_icon;
static bool g_icon_owned;
static bool g_icon_added;
static bool g_class_registered;
static bool g_interactive;
static bool g_ignore_next_left_up;
static bool g_menu_open;
static UINT g_taskbar_created;
static ULONGLONG g_menu_closed_ms;

static int32_t g_events[TRAY_QUEUE_CAP];
static uint32_t g_event_head;
static uint32_t g_event_tail;
static uint32_t g_event_count;

// Hover tooltip lists the full shortcut reference directly (multiline, CRLF) so users do not need
// to open the menu; keep each string under the 127-character `szTip` limit.
static const wchar_t *tray_tip_text(bool interactive) {
    if (!ready) return L"ScreenInk · 正在准备书写…";
    return interactive
        ? L"ScreenInk \u00B7 \u4E66\u5199\u6A21\u5F0F\r\n"
          L"Alt+Z \u9000\u51FA\u4E66\u5199 \u00B7 Esc \u56DE\u7A7F\u900F \u00B7 Ctrl+Shift+E \u6A61\u76AE\r\n"
          L"B \u753B\u7B14 \u00B7 E \u6A61\u76AE \u00B7 A \u5168\u6E05\r\n"
          L"Ctrl+Z/Y \u64A4\u9500/\u91CD\u505A \u00B7 [ ] \u7B14\u5BBD \u00B7 1-6 \u989C\u8272"
        : L"ScreenInk \u00B7 \u7A7F\u900F\u6A21\u5F0F\r\n"
          L"Alt+Z \u5F00\u59CB\u4E66\u5199 \u00B7 Ctrl+Shift+E \u6A61\u76AE\r\n"
          L"\u4E66\u5199\uFF1AB \u753B\u7B14 \u00B7 E \u6A61\u76AE \u00B7 A \u5168\u6E05\r\n"
          L"Ctrl+Z/Y \u64A4\u9500/\u91CD\u505A \u00B7 [ ] \u7B14\u5BBD \u00B7 1-6 \u989C\u8272 \u00B7 Esc \u56DE\u7A7F\u900F";
}

// Adds a `快捷键说明` submenu with read-only shortcut reference rows. Kept as a submenu so the
// hints stay reachable after the startup OSD disappears.
static void tray_add_shortcut_menu(HMENU menu) {
    HMENU help = CreatePopupMenu();
    if (help == NULL) return;
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"\u4E66\u5199 / \u7A7F\u900F\tAlt+Z / Ctrl+Alt+D");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"\u6A61\u76AE\tCtrl+Shift+E / Ctrl+Alt+E");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"\u753B\u7B14 / \u6A61\u76AE\tB / E");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"清空批注和草稿\tA");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"草稿纸显示 / 收起\tAlt+X");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"\u64A4\u9500 / \u91CD\u505A\tCtrl+Z / Ctrl+Y");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"\u7B14\u5BBD\u8C03\u7EC6 / \u8C03\u7C97\t[ / ]");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"\u989C\u8272 1-6\t1 \u2026 6");
    AppendMenuW(help, MF_STRING | MF_GRAYED, 0u, L"\u56DE\u7A7F\u900F\u6A21\u5F0F\tEsc");
    if (!AppendMenuW(menu, MF_POPUP, (UINT_PTR)help, L"\u5FEB\u6377\u952E\u8BF4\u660E")) {
        (void)DestroyMenu(help);
    }
}

static void tray_copy_w(wchar_t *dst, size_t cap, const wchar_t *src) {
    if (cap == 0u) return;
    size_t i = 0u;
    while (i + 1u < cap && src[i] != L'\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = L'\0';
}

static void tray_queue_clear(void) {
    g_event_head = 0u;
    g_event_tail = 0u;
    g_event_count = 0u;
}

static void tray_enqueue(int32_t event) {
    if (stopping) return;
    AcquireSRWLockExclusive(&queue_lock);
    if (g_event_count == TRAY_QUEUE_CAP) {
        g_event_head = (g_event_head + 1u) % TRAY_QUEUE_CAP;
        g_event_count--;
    }
    g_events[g_event_tail] = event;
    g_event_tail = (g_event_tail + 1u) % TRAY_QUEUE_CAP;
    g_event_count++;
    if (g_host) (void)ui_win_post_wake(g_host);
    ReleaseSRWLockExclusive(&queue_lock);
}

static bool tray_add_icon(void) {
    if (g_hwnd == NULL || g_icon == NULL) return false;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = TRAY_UID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = TRAY_CALLBACK_MESSAGE;
    nid.hIcon = g_icon;
    tray_copy_w(nid.szTip, ARRAYSIZE(nid.szTip), tray_tip_text(g_interactive));
    return Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
}

static void tray_update_tip(void) {
    if (!g_icon_added || g_hwnd == NULL) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = TRAY_UID;
    nid.uFlags = NIF_TIP;
    tray_copy_w(nid.szTip, ARRAYSIZE(nid.szTip), tray_tip_text(g_interactive));
    (void)Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void tray_remove_icon(void) {
    if (!g_icon_added || g_hwnd == NULL) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = TRAY_UID;
    (void)Shell_NotifyIconW(NIM_DELETE, &nid);
    g_icon_added = false;
}

static void tray_show_menu(HWND hwnd) {
    if (g_menu_open) return;
    HMENU menu = CreatePopupMenu();
    if (menu == NULL) return;
    g_menu_open = true;
    UINT toggle_flags = MF_STRING | (g_interactive ? MF_CHECKED : 0u);
    AppendMenuW(menu, toggle_flags, TRAY_MENU_TOGGLE, L"\u4E66\u5199\u6A21\u5F0F (Alt+Z)");
    AppendMenuW(menu, MF_SEPARATOR, 0u, NULL);
    tray_add_shortcut_menu(menu);
    AppendMenuW(menu, MF_STRING, TRAY_MENU_RETRY, L"\u91CD\u8BD5\u6CE8\u518C\u70ED\u952E");
    AppendMenuW(menu, MF_SEPARATOR, 0u, NULL);
    AppendMenuW(menu, MF_STRING, TRAY_MENU_QUIT, L"\u9000\u51FA ScreenInk");

    POINT pt;
    if (!GetCursorPos(&pt)) {
        pt.x = 0;
        pt.y = 0;
    }
    (void)SetForegroundWindow(hwnd);
    UINT cmd = (UINT)TrackPopupMenu(
        menu,
        TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD,
        pt.x,
        pt.y,
        0,
        hwnd,
        NULL
    );
    (void)PostMessageW(hwnd, WM_NULL, 0u, 0);
    (void)DestroyMenu(menu);
    g_menu_open = false;
    g_menu_closed_ms = GetTickCount64();
    if (cmd == TRAY_MENU_TOGGLE) {
        tray_enqueue(TRAY_EVENT_TOGGLE);
    } else if (cmd == TRAY_MENU_RETRY) {
        tray_enqueue(TRAY_EVENT_RETRY);
    } else if (cmd == TRAY_MENU_QUIT) {
        tray_enqueue(TRAY_EVENT_QUIT);
    }
}

static LRESULT CALLBACK tray_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (stopping) return DefWindowProcW(hwnd, msg, wp, lp);
    if (g_taskbar_created != 0u && msg == g_taskbar_created) {
        // Explorer restarted: the old icon vanished with the old taskbar; add a fresh one.
        g_icon_added = false;
        g_icon_added = tray_add_icon();
        return 0;
    }
    switch (msg) {
        case WM_CLOSE:
            tray_enqueue(TRAY_EVENT_QUIT);
            return 0;
        case WM_HOTKEY:
            if (wp == 1) tray_enqueue(TRAY_EVENT_TOGGLE);
            return 0;
        case TRAY_HANDOFF:
            if (early_key) UnregisterHotKey(hwnd, 1);
            early_key = false;
            return 0;
        case TRAY_READY:
            ready = true;
            g_interactive = wp != 0;
            tray_update_tip();
            if (!g_interactive) {
                if (lp) osd_show(L"ScreenInk 已就绪    Alt+Z 开始书写", OSD_READY_MS, false);
                else osd_show(g_icon_added ? L"Alt+Z 暂不可用，请点击托盘图标书写" : L"Alt+Z 暂不可用，托盘图标添加失败", OSD_CONFLICT_MS, false);
            }
            return 0;
        case TRAY_STATE:
            g_interactive = wp != 0;
            if (g_interactive) osd_hide();
            tray_update_tip();
            return 0;
        case TRAY_STOP:
            stopping = true;
            if (g_menu_open) EndMenu();
            if (early_key) UnregisterHotKey(hwnd, 1);
            tray_remove_icon();
            if (wp) osd_show(L"ScreenInk 启动失败", OSD_FAILURE_MS, true);
            else osd_show(L"ScreenInk 已退出", OSD_EXIT_MS, true);
            return 0;
        case TRAY_CALLBACK_MESSAGE: {
            UINT ev = (UINT)LOWORD(lp);
            if (ev == WM_LBUTTONUP) {
                if (g_ignore_next_left_up) {
                    g_ignore_next_left_up = false;
                } else {
                    tray_enqueue(TRAY_EVENT_TOGGLE);
                }
            } else if (ev == WM_LBUTTONDBLCLK) {
                // A double click produces UP -> DBLCLK -> UP; the first UP already toggled.
                g_ignore_next_left_up = true;
            } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
                ULONGLONG now = GetTickCount64();
                if (g_menu_closed_ms == 0u || now - g_menu_closed_ms >= 300u) {
                    tray_show_menu(hwnd);
                }
            }
            return 0;
        }
        case WM_NCDESTROY:
            if (hwnd == g_hwnd) g_hwnd = NULL;
            return DefWindowProcW(hwnd, msg, wp, lp);
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static int32_t tray_create(void) {
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!g_class_registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = tray_wnd_proc;
        wc.hInstance = inst;
        wc.lpszClassName = TRAY_CLASS_NAME;
        if (RegisterClassExW(&wc) != 0u) {
            g_class_registered = true;
        } else if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return 0;
        } else {
            g_class_registered = true;
        }
    }
    if (g_hwnd == NULL) {
        g_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW,
            TRAY_CLASS_NAME,
            TRAY_WINDOW_TITLE,
            WS_OVERLAPPED,
            0,
            0,
            0,
            0,
            NULL,
            NULL,
            inst,
            NULL
        );
        if (g_hwnd == NULL) return 0;
        early_key = RegisterHotKey(g_hwnd, 1, MOD_ALT | MOD_NOREPEAT, 'Z') != FALSE;
    }
    if (g_taskbar_created == 0u) {
        g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    }
    if (g_icon == NULL) {
        g_icon = (HICON)LoadImageW(
            inst,
            MAKEINTRESOURCEW(SCREENINK_ICON_ID),
            IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON),
            GetSystemMetrics(SM_CYSMICON),
            LR_DEFAULTCOLOR
        );
        g_icon_owned = g_icon != NULL;
        if (g_icon == NULL) g_icon = LoadIconW(NULL, IDI_APPLICATION);
    }
    if (g_icon_added) {
        tray_update_tip();
        return 1;
    }
    g_icon_added = tray_add_icon();
    return 1;
}

static DWORD WINAPI tray_thread(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int ok = tray_create();
    SetEvent(started);
    if (!ok) return 1;
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    osd_hide();
    tray_remove_icon();
    if (g_icon != NULL) {
        if (g_icon_owned) (void)DestroyIcon(g_icon);
        g_icon = NULL;
        g_icon_owned = false;
    }
    if (g_hwnd != NULL) {
        (void)DestroyWindow(g_hwnd);
        g_hwnd = NULL;
    }
    g_interactive = false;
    g_ignore_next_left_up = false;
    g_menu_open = false;
    g_menu_closed_ms = 0u;
    tray_queue_clear();
    return 0;
}

void screenink_tray_start(void) {
    started = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (started) thread = CreateThread(NULL, 0, tray_thread, NULL, 0, NULL);
}

void screenink_tray_handoff(uint64_t host) {
    if (!thread) return;
    WaitForSingleObject(started, INFINITE);
    if (g_hwnd) SendMessageW(g_hwnd, TRAY_HANDOFF, 0, 0);
    AcquireSRWLockExclusive(&queue_lock);
    g_host = host;
    ReleaseSRWLockExclusive(&queue_lock);
}

void screenink_tray_attach(int32_t interactive, int32_t key) {
    if (g_hwnd) PostMessageW(g_hwnd, TRAY_READY, interactive, key);
}

void screenink_tray_detach(int32_t failed) {
    if (!thread) return;
    WaitForSingleObject(started, INFINITE);
    AcquireSRWLockExclusive(&queue_lock);
    g_host = 0;
    ReleaseSRWLockExclusive(&queue_lock);
    if (g_hwnd) SendMessageW(g_hwnd, TRAY_STOP, failed, 0);
}

void screenink_tray_join(void) {
    if (thread) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    if (started) CloseHandle(started);
}

void screenink_tray_set_state(int32_t interactive) {
    if (g_hwnd) PostMessageW(g_hwnd, TRAY_STATE, interactive, 0);
}

int32_t screenink_tray_poll_event(void) {
    AcquireSRWLockExclusive(&queue_lock);
    int32_t event = TRAY_EVENT_NONE;
    if (g_event_count) {
        event = g_events[g_event_head];
        g_event_head = (g_event_head + 1u) % TRAY_QUEUE_CAP;
        g_event_count--;
    }
    ReleaseSRWLockExclusive(&queue_lock);
    return event;
}
