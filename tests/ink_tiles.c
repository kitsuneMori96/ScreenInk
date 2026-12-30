#include <assert.h>
#include <stdio.h>
#include "../win/ink_tiles.c"

static uint32_t result[256*256], reference[256*256];
void *ui_win_hwnd_for_host(uint64_t h) { (void)h; return NULL; }
float blood_ui_ui_scale(uint64_t h) { (void)h; return 1; }
uint64_t blood_ui_image(uint64_t host,uint64_t image,const uint8_t *src,uint64_t len,uint64_t w,uint64_t h) {
    assert(host && len == 4*w*h && len <= sizeof result);
    memcpy(result,src,len);
    return image ? image : 1;
}

static void render(unsigned epoch,unsigned rev,unsigned n,unsigned crop,float pressure) {
    screenink_overlay_frame(1,256);
    assert(screenink_overlay_tile(epoch,0,rev,crop,crop)==0);
    assert(screenink_overlay_resume()==0);
    for (unsigned i=(unsigned)screenink_overlay_prefix(); i<n; ++i) {
        float w=2.f;
        if (i+1==n) { screenink_overlay_snapshot(i); w=pressure; }
        if (!i) screenink_overlay_start_ink(0xff0000,20,80,w);
        else screenink_overlay_next_ink(20+i,80+15*sinf(i*.12f),w);
    }
    screenink_overlay_end_ink();
    assert(screenink_overlay_upload()==1);
}

int main(void) {
    render(1,1,200,0,4);
    assert(result[80*256+20]==0xff0000ff);
    memcpy(reference,result,sizeof result);
    for (unsigned i=1;i<=200;++i) render(2,i,i,0,2);
    render(2,201,200,0,4);
    assert(!memcmp(reference,result,sizeof result));
    screenink_overlay_frame(1,256);
    assert(screenink_overlay_tile(2,0,201,0,0)==1);
    render(2,201,200,16,4);
    for (int i=0;i<240;++i) assert(!memcmp(reference+(i+16)*256+16,result+i*240,240*4));
    render(3,1,1,0,2);
    assert(result[80*256+20] && !result[80*256+21+52]);
    memcpy(reference,result,sizeof result);
    for (int i=1;i<=220;++i) {
        screenink_overlay_frame(1,256);
        assert(screenink_overlay_tile(3,i,1,0,0)==0);
        assert(!screenink_overlay_resume() && !screenink_overlay_prefix());
        screenink_overlay_snapshot(0);
        screenink_overlay_start_ink(0x00ffff,20,80,2);
        screenink_overlay_end_ink();
        assert(screenink_overlay_upload());
        assert(resident<=24u*1024*1024);
    }
    render(3,1,1,0,2);
    assert(!memcmp(reference,result,sizeof result));
    puts("ink tiles: incremental, pressure, crop, epoch and eviction OK");
}
