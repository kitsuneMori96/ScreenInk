// Paper tiles: straight-alpha sRGB for Blood's D3D12 image sampler. Main thread only.
#include <windows.h>
#include <stdint.h>
#include <math.h>
#include <stdlib.h>

extern void *ui_win_hwnd_for_host(uint64_t);
extern float blood_ui_ui_scale(uint64_t);
extern uint64_t blood_ui_image(uint64_t, uint64_t, const uint8_t *, uint64_t, uint64_t, uint64_t);

typedef struct { float x, y, r; } Point;
typedef struct {
    uint64_t image, epoch, cell, revision, used;
    uint32_t *pixels;
    unsigned side, left, top;
    uint64_t span, points;
    Point prev, tip;
    uint32_t color;
} Tile;

// Keep spare image descriptors for other UI elements. CPU mirrors are bounded separately.
static Tile pool[192], *current;
static uint64_t owner, frame;
static unsigned side;
static float scale;
static size_t resident;
static uint32_t *scratch, *target;
static unsigned scratch_side;

float screenink_overlay_frame(uint64_t host, float size) {
    if (owner != host) {
        for (unsigned i=0; i<ARRAYSIZE(pool); ++i) free(pool[i].pixels);
        memset(pool, 0, sizeof pool);
        resident = 0;
        owner = host;
    }
    ++frame;
    UINT dpi = GetDpiForWindow((HWND)ui_win_hwnd_for_host(host));
    float ratio = dpi / 96.f * blood_ui_ui_scale(host);
    side = (unsigned)roundf(size * fminf(3.f, fmaxf(1.f, ratio)));
    scale = side / size;
    return scale;
}

// Returns the cached image, zero for a miss, or -1 to use the vector fallback.
int32_t screenink_overlay_tile(uint64_t epoch, uint64_t cell, uint64_t revision, unsigned left, unsigned top) {
    if (left >= side || top >= side) return -1;
    const size_t bytes = side * side * sizeof(uint32_t);
    if (scratch_side != side) {
        uint32_t *buf=realloc(scratch,bytes);
        if (!buf) return -1;
        scratch=buf;
        scratch_side=side;
    }
    Tile *old = NULL;
    for (unsigned i=0; i<ARRAYSIZE(pool); ++i) {
        Tile *t = &pool[i];
        if (t->pixels && t->epoch == epoch && t->cell == cell && t->side == side) {
            old = t;
            break;
        }
        if (t->used != frame && (!old || (!t->pixels && old->pixels) ||
            ((t->pixels == NULL) == (old->pixels == NULL) && t->used < old->used))) old = t;
    }
    if (!old) return -1;
    current = old;
    current->used = frame;
    if (old->pixels && old->epoch == epoch && old->cell == cell && old->side == side && old->revision == revision) {
        if (old->left == left && old->top == top) return (int32_t)old->image;
        old->left = left;
        old->top = top;
        return 0; // Restore the mutable tail before uploading the new crop.
    }
    old->left = left;
    old->top = top;
    if (old->side != side) {
        old->revision = 0;
        free(old->pixels);
        resident -= old->side * old->side * sizeof(uint32_t);
        old->side = 0;
        old->pixels = NULL;
        while (resident + bytes > 24u * 1024 * 1024) {
            Tile *victim = NULL;
            for (unsigned i=0; i<ARRAYSIZE(pool); ++i) {
                Tile *t = &pool[i];
                if (t->pixels && t->used < frame && (!victim || t->used < victim->used)) victim = t;
            }
            if (!victim) break; // Visible tiles must stay pinned for the entire frame.
            resident -= victim->side * victim->side * sizeof(uint32_t);
            free(victim->pixels);
            victim->pixels = NULL;
            victim->side = 0;
            // Reuse the evicted descriptor before allocating another GPU texture.
            if (!old->image) {
                old->image = victim->image;
                victim->image = 0;
            }
        }
        old->pixels = malloc(bytes);
        if (!old->pixels) return -1;
        old->side = side;
        resident += bytes;
    }
    if (old->epoch != epoch || old->cell != cell || !old->revision || old->side != side) {
        memset(old->pixels, 0, bytes);
        old->span = old->points = 0;
    }
    old->epoch = epoch;
    old->cell = cell;
    old->revision = revision;
    return 0;
}

static Point mid(Point a, Point b) {
    return (Point){(a.x+b.x)*.5f, (a.y+b.y)*.5f, (a.r+b.r)*.5f};
}

// Analytic distance to a tapered round-capped segment. Union overlapping coverage
// instead of repeatedly darkening the joins of densely sampled handwriting.
static void line(Point a, Point b, uint32_t rgb) {
    float dx=b.x-a.x, dy=b.y-a.y, len2=dx*dx+dy*dy;
    float pad=fmaxf(a.r,b.r)+1.f;
    int x0=(int)fmaxf(0,fminf(a.x,b.x)-pad), x1=(int)fminf(side,fmaxf(a.x,b.x)+pad);
    int y0=(int)fmaxf(0,fminf(a.y,b.y)-pad), y1=(int)fminf(side,fmaxf(a.y,b.y)+pad);
    for (int y=y0; y<y1; ++y) for (int x=x0; x<x1; ++x) {
        float u=x+.5f-a.x, v=y+.5f-a.y;
        float t=len2>0 ? fminf(1,fmaxf(0,(u*dx+v*dy)/len2)) : 0;
        u-=dx*t; v-=dy*t;
        float r=a.r+(b.r-a.r)*t;
        float coverage=fminf(1,r+.5f-sqrtf(u*u+v*v));
        if (coverage<=0) continue;
        uint32_t *p=&target[y*side+x];
        unsigned alpha=(unsigned)(coverage*255+.5f);
        if ((*p & 0xffffffu)==rgb && (*p>>24)>=alpha) continue;
        if (*p && alpha<255 && (*p & 0xffffffu)!=rgb) {
            unsigned under=(*p>>24)*(255-alpha)/255, total=under+alpha;
            if (!total) continue;
            uint32_t mixed=total<<24;
            for (int shift=0; shift<24; shift+=8)
                mixed|=((((rgb>>shift)&255)*alpha+((*p>>shift)&255)*under)/total)<<shift;
            *p=mixed;
        } else *p=rgb|(alpha<<24);
    }
}

static void quad(Point a, Point b, Point c, uint32_t rgb, int depth) {
    float dx=a.x-2*b.x+c.x, dy=a.y-2*b.y+c.y;
    if (depth>=8 || dx*dx+dy*dy<.25f) { line(a,c,rgb); return; }
    Point ab=mid(a,b), bc=mid(b,c), m=mid(ab,bc);
    quad(a,ab,m,rgb,depth+1);
    quad(m,bc,c,rgb,depth+1);
}

static Point prev, tip;
static uint32_t color;
uint64_t screenink_overlay_resume(void) {
    target=current->pixels;
    prev=current->prev;
    tip=current->tip;
    color=current->color;
    return current->span;
}

// The final sample can still change pressure. Keep it and the end cap out of
// the permanent raster until the next sample or a different stroke arrives.
uint64_t screenink_overlay_prefix(void) { return current->points; }

void screenink_overlay_snapshot(uint64_t points) {
    current->points=points;
    current->prev=prev;
    current->tip=tip;
    current->color=color;
    memcpy(scratch,current->pixels,side*side*4);
    target=scratch;
}
static Point sample(float x,float y,float w) {
    return (Point){x*scale,y*scale,fmaxf(.45f,w*scale*.5f)};
}

void screenink_overlay_start_ink(uint32_t rgb,float x,float y,float w) {
    color=(rgb>>16)|(rgb&0xff00)|((rgb&255)<<16);
    prev=tip=sample(x,y,w);
}

void screenink_overlay_next_ink(float x,float y,float w) {
    Point next=sample(x,y,w), end=mid(tip,next);
    float ax=tip.x-prev.x, ay=tip.y-prev.y, bx=end.x-tip.x, by=end.y-tip.y;
    // Bound smoothing at corners and reversals, including sparse fast strokes.
    float turn=ax*bx+ay*by;
    if (turn<=0 || (ax-bx)*(ax-bx)+(ay-by)*(ay-by)>16*scale*scale) {
        line(prev,tip,color);
        line(tip,end,color);
    } else quad(prev,tip,end,color,0);
    prev=end;
    tip=next;
}

void screenink_overlay_end_ink(void) {
    line(prev,tip,color);
    if (target==current->pixels) {
        ++current->span;
        current->points=0;
    }
}

uint32_t screenink_overlay_upload(void) {
    unsigned w=side-current->left, h=side-current->top;
    uint32_t *src=target+current->top*side+current->left;
    uint32_t *crop=NULL;
    if (current->left) {
        crop=malloc(w*h*4);
        if (!crop) { current->revision=0; return 0; }
        for (unsigned y=0; y<h; ++y) memcpy(crop+y*w,src+y*side,w*4);
        src=crop;
    }
    uint64_t id=blood_ui_image(owner,current->image,(uint8_t*)src,w*h*4,w,h);
    free(crop);
    if (id) current->image=id;
    else current->revision=0;
    return (uint32_t)id;
}
