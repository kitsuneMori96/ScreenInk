// Included only by tray_win.c. All window and GDI state belongs to the tray thread.
#define OSD_IN_MS 100u
#define OSD_OUT_MS 180u
#define OSD_READY_MS 1200u
#define OSD_EXIT_MS 800u
#define OSD_CONFLICT_MS 2500u
#define OSD_FAILURE_MS 3000u
static HWND osd;
static HFONT osd_font;
static ULONGLONG osd_start;
static UINT osd_hold;
static bool osd_final;

static void osd_hide(void) {
    if (osd) DestroyWindow(osd);
    osd = NULL;
    if (osd_font) DeleteObject(osd_font);
    osd_font = NULL;
}

static LRESULT CALLBACK osd_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        SetDCBrushColor(dc, RGB(31, 36, 46));
        FillRect(dc, &r, GetStockObject(DC_BRUSH));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(247, 249, 255));
        HGDIOBJ old = SelectObject(dc, osd_font);
        wchar_t text[128];
        GetWindowTextW(w, text, ARRAYSIZE(text));
        DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, old);
        EndPaint(w, &ps);
        return 0;
    }
    if (msg == WM_TIMER && w == osd) {
        ULONGLONG elapsed = GetTickCount64() - osd_start;
        UINT fade = OSD_IN_MS + osd_hold;
        UINT end = fade + OSD_OUT_MS;
        UINT next = 16;
        BYTE alpha = 248;
        if (elapsed >= end) {
            osd_hide();
            if (osd_final) PostQuitMessage(0);
            return 0;
        }
        if (elapsed < OSD_IN_MS) alpha = (BYTE)(248 * elapsed / OSD_IN_MS);
        else if (elapsed < fade) next = (UINT)(fade - elapsed);
        else alpha = (BYTE)(248 * (end - elapsed) / OSD_OUT_MS);
        if (!SetLayeredWindowAttributes(w, 0, alpha, LWA_ALPHA) || !SetTimer(w, 1, next, NULL)) {
            osd_hide();
            if (osd_final) PostQuitMessage(0);
        }
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void osd_show(const wchar_t *text, UINT hold, bool final) {
    osd_hide();
    osd_final = final;
    WNDCLASSW wc = {0};
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = osd_proc;
    wc.lpszClassName = L"ScreenInkOSD";
    RECT area;
    if ((!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) ||
        !SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) goto fail;
    osd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
        wc.lpszClassName, text, WS_POPUP, area.left, area.top, 1, 1, NULL, NULL, wc.hInstance, NULL);
    if (!osd) goto fail;
    UINT dpi = GetDpiForWindow(osd);
    osd_font = CreateFontW(-MulDiv(15, dpi, 96), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Microsoft YaHei UI");
    if (!osd_font) goto fail;
    HDC dc = GetDC(osd);
    if (!dc) goto fail;
    HGDIOBJ old = SelectObject(dc, osd_font);
    SIZE size = {0};
    BOOL measured = GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
    SelectObject(dc, old);
    ReleaseDC(osd, dc);
    if (!measured) goto fail;
    int width = size.cx + MulDiv(40, dpi, 96), height = size.cy + MulDiv(20, dpi, 96);
    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, height, height);
    if (!region) goto fail;
    if (!SetWindowRgn(osd, region, FALSE)) { DeleteObject(region); goto fail; }
    osd_start = GetTickCount64();
    osd_hold = hold;
    if (!SetLayeredWindowAttributes(osd, 0, 1, LWA_ALPHA) ||
        !SetWindowPos(osd, HWND_TOPMOST, (area.left + area.right - width) / 2,
            area.bottom - height - MulDiv(32, dpi, 96), width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW) ||
        !SetTimer(osd, 1, 16, NULL)) goto fail;
    return;
fail:
    osd_hide();
    if (final) PostQuitMessage(0);
}
