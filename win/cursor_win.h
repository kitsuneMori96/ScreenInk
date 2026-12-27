// Included by pen_win.c. Cursor changes never invalidate the ink canvas.
enum CursorShape { ARROW, OPEN_HAND, FIST, RING, MOVE_PAPER, EW, NS, NWSE, NESW };
typedef struct {
    int enabled, grab, eraser, panning;
    float x, y, w, h, grip, edge, radius;
} CursorState;
static CursorState cursor_state;
static HCURSOR custom_cursor[4];
static int cursor_lock = -1;
static POINT cursor_pt;
static bool cursor_known;
static bool cursor_pen;
static HWND cursor_popup;
static HCURSOR popup_icon;
static int popup_size;
static POINT popup_pt;

static void cursor_hide_popup(void) {
    if (cursor_popup && popup_icon) ShowWindow(cursor_popup,SW_HIDE);
    popup_icon=NULL;
}

// Windows can suppress the system cursor during pen input even after SetCursor succeeds.
// Paint only a cursor-sized, non-activating, click-through window in that case.
static LRESULT CALLBACK cursor_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_NCHITTEST) return HTTRANSPARENT;
    if (msg==WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc=BeginPaint(w,&ps);
        SetDCBrushColor(dc,RGB(255,0,255));
        FillRect(dc,&ps.rcPaint,(HBRUSH)GetStockObject(DC_BRUSH));
        if (popup_icon) DrawIconEx(dc,0,0,popup_icon,popup_size,popup_size,0,NULL,DI_NORMAL);
        EndPaint(w,&ps);
        return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}

static void cursor_fallback(POINT pt,HCURSOR icon) {
    CURSORINFO info={sizeof(info)};
    if (!icon || !GetCursorInfo(&info) || !(info.flags & CURSOR_SUPPRESSED)) {
        cursor_hide_popup();
        return;
    }
    if (!cursor_popup) {
        WNDCLASSW wc={0};
        wc.lpfnWndProc=cursor_proc;
        wc.hInstance=GetModuleHandleW(NULL);
        wc.lpszClassName=L"ScreenInkPenCursor";
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        popup_size=(int)(32*pen_ui_scale()+.5f);
        cursor_popup=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            wc.lpszClassName,L"",WS_POPUP,0,0,popup_size,popup_size,g_hwnd,NULL,wc.hInstance,NULL);
        if (!cursor_popup) return;
        if (!SetLayeredWindowAttributes(cursor_popup,RGB(255,0,255),255,LWA_COLORKEY)) {
            DestroyWindow(cursor_popup);
            cursor_popup=NULL;
            return;
        }
    }
    if (!ClientToScreen(g_hwnd,&pt)) return;
    if (!cursor_pen && WindowFromPoint(pt)!=g_hwnd && GetCapture()!=g_hwnd) {
        cursor_hide_popup();
        return;
    }
    bool changed=popup_icon!=icon;
    if (!changed && popup_pt.x==pt.x && popup_pt.y==pt.y) return;
    popup_pt=pt;
    popup_icon=icon;
    SetWindowPos(cursor_popup,HWND_TOPMOST,pt.x-popup_size/2,pt.y-popup_size/2,0,0,
        SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
    if (changed) RedrawWindow(cursor_popup,NULL,NULL,RDW_INVALIDATE|RDW_UPDATENOW);
}

static int cursor_shape(CursorState s, float x, float y, bool hud) {
    if (!s.enabled) return ARROW;
    if (s.panning) return FIST;
    if (hud) return ARROW;
    if (s.grab) return OPEN_HAND;
    float u = x - s.x, v = y - s.y;
    if (u >= 0 && u < s.w && v >= 0 && v < s.h) {
        if (v < s.grip && u >= s.w/2 - s.grip && u <= s.w/2 + s.grip) return MOVE_PAPER;
        bool left = u < s.grip, top = v < s.grip;
        if ((left || u >= s.w-s.grip) && (top || v >= s.h-s.grip)) return left == top ? NWSE : NESW;
        if (u < s.edge || u >= s.w-s.edge) return EW;
        if (v < s.edge || v >= s.h-s.edge) return NS;
    }
    return s.eraser ? RING : ARROW;
}

// Hand silhouette in a 32-unit square. Grow the rounded strokes for the black outline.
static bool hand_pixel(float x, float y, bool closed, float border) {
    static const float open[][5] = {
        {10,16,8,7,1.65f}, {14,16,14,4,1.65f}, {18,16,20,6,1.65f},
        {22,17,26,10,1.6f}, {11,23,4,15,2}, {12,19,21,19,3.8f}, {15,23,19,23,4.5f}
    };
    static const float fist[][5] = {
        {9,17,9,11,2}, {14,17,14,9,2}, {19,17,19,10,2}, {24,17,24,12,2},
        {11,22,6,16,2.4f}, {11,19,22,19,4}, {14,23,19,23,4.5f}
    };
    for (int i=0; i<7; ++i) {
        const float *p = closed ? fist[i] : open[i];
        float dx=p[2]-p[0], dy=p[3]-p[1], r=p[4]+border;
        float t=((x-p[0])*dx+(y-p[1])*dy)/(dx*dx+dy*dy);
        t=t<0 ? 0 : t>1 ? 1 : t;
        float a=x-p[0]-dx*t, b=y-p[1]-dy*t;
        if (a*a+b*b <= r*r) return true;
    }
    return false;
}

static HCURSOR make_cursor(int shape, float scale, float radius) {
    int n = (int)(32*scale+0.5f);
    if (n < 16) n=16;
    if (n > 256) n=256;
    int stride=((n+15)/16)*2;
    BYTE mask[256*32], pixels[256*32];
    memset(mask, 255, sizeof(mask));
    memset(pixels, 0, sizeof(pixels));
    for (int j=0; j<n; ++j) for (int i=0; i<n; ++i) {
        float x=(i-n/2)*32.0f/n, y=(j-n/2)*32.0f/n;
        bool white;
        if (shape == RING) {
            float d=x*x+y*y;
            if (d<(radius-1.6f)*(radius-1.6f) || d>(radius+1.6f)*(radius+1.6f)) continue;
            white=d>=(radius-.65f)*(radius-.65f) && d<=(radius+.65f)*(radius+.65f);
        } else {
            if (!hand_pixel(x+16,y+16,shape==FIST,1.25f)) continue;
            white=hand_pixel(x+16,y+16,shape==FIST,0);
            if (shape==FIST && y==0 && x>=-6 && x<=5) white=false;
        }
        int k=j*stride+i/8;
        BYTE bit=(BYTE)(128u>>(i%8));
        mask[k] &= (BYTE)~bit;
        if (white) pixels[k] |= bit;
    }
    return CreateCursor(GetModuleHandleW(NULL),n/2,n/2,n,n,mask,pixels);
}

static void cursor_release(void) {
    if (cursor_popup) DestroyWindow(cursor_popup);
    cursor_popup=NULL;
    popup_icon=NULL;
    cursor_pen=false;
    for (int i=OPEN_HAND; i<=RING; ++i) {
        if (!custom_cursor[i]) continue;
        if (GetCursor()==custom_cursor[i]) SetCursor(LoadCursorW(NULL,MAKEINTRESOURCEW(32512)));
        DestroyCursor(custom_cursor[i]);
        custom_cursor[i]=NULL;
    }
    cursor_known=false;
    cursor_lock=-1;
    cursor_state.enabled=0;
}

static void cursor_at(POINT pt, bool down) {
    if (!cursor_state.enabled) return;
    cursor_known=true;
    cursor_pt=pt;
    float x,y;
    pen_logical_from_client(pt,&x,&y);
    int shape=cursor_shape(cursor_state,x,y,pen_in_hud(x,y));
    if (down) cursor_lock=shape==OPEN_HAND ? FIST : shape;
    if (cursor_lock>=0) shape=cursor_lock;
    static const WORD system_ids[]={32512,0,0,0,32646,32644,32645,32642,32643};
    HCURSOR h;
    if (shape>=OPEN_HAND && shape<=RING) {
        if (!custom_cursor[shape]) custom_cursor[shape]=make_cursor(shape,pen_ui_scale(),cursor_state.radius);
        h=custom_cursor[shape];
    } else h=LoadCursorW(NULL,MAKEINTRESOURCEW(system_ids[shape]));
    if (h && GetCursor()!=h) SetCursor(h);
    cursor_fallback(pt,shape==ARROW ? NULL : h);
}

void screenink_pen_cursor(int32_t enabled, int32_t grab, int32_t eraser, int32_t pan,
    float x, float y, float w, float h, float grip, float edge, float radius) {
    CursorState next={enabled,grab,eraser,pan,x,y,w,h,grip,edge,radius};
    if (!enabled) {
        if (cursor_state.enabled) cursor_release();
        return;
    }
    if (!g_hwnd) return;
    if (!cursor_known) {
        POINT pt;
        if (GetCursorPos(&pt) && WindowFromPoint(pt)==g_hwnd && ScreenToClient(g_hwnd,&pt)) {
            cursor_known=true;
            cursor_pt=pt;
        }
    }
    cursor_state=next;
    if (cursor_known) cursor_at(cursor_pt,false);
}
