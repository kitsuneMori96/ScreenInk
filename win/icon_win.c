// Win32 window icon shim for ScreenInk.
//
// The overlay window is created by the `ui` package, which has no API for setting an application
// icon. This shim loads the icon resource embedded in `screenink.exe` (see `win/screenink.rc`)
// and attaches it to the overlay HWND so Alt+Tab / window switchers show the ScreenInk icon.

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>

// Defined by the `ui` package's Win32 shell (`win/shell_win.c`): resolves the shell's opaque
// host token to the native HWND (same contract as `win/pen_win.c`).
extern void *ui_win_hwnd_for_host(uint64_t host);

// Resource id shared with `win/screenink.rc`.
#define SCREENINK_ICON_ID 101

// Attaches the embedded icon to the window behind `host`. Failure is non-fatal: the window
// simply keeps the default icon. Call again after the overlay window is recreated.
void screenink_icon_attach(uint64_t host) {
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (!hwnd) return;
    HINSTANCE inst = GetModuleHandleW(NULL);
    HICON big = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(SCREENINK_ICON_ID), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                  LR_DEFAULTCOLOR);
    HICON small = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(SCREENINK_ICON_ID), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                    LR_DEFAULTCOLOR);
    if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
}
