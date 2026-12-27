// Exercise the actual WIC and GDI+ code on a memory bitmap, no screen access.
#include "../../platform/win/win_shot.c"
#include <assert.h>

const wchar_t *ct_workspace_init(uint64_t key) { (void)key; return NULL; }
void ct_workspace_allow_foreground(void) {}
void ct_workspace_pump(BOOL active) { (void)active; }
BOOL ct_is_workspace(void) { return FALSE; }
void ct_workspace_reveal(HWND h) { (void)h; }
uint8_t *win_shot_window(HWND target, DWORD pid, int *w, int *h) {
    (void)target; (void)pid; (void)w; (void)h;
    abort();
}

static uint8_t *render_png(Shot *s, uint8_t *src, size_t *length) {
    uint8_t *pixels=render_pixels(s,src);
    assert(pixels);
    uint8_t *png=win_shot_encode(pixels,s->crop.w,s->crop.h,length);
    free(pixels);
    return png;
}

int main(void) {
    ULONG_PTR token=0;
    GpStart start={1,NULL,FALSE,FALSE};
    assert(!GdiplusStartup(&token,&start,NULL));
    Shot *s=calloc(1,sizeof(*s));
    shot_init(s,800,600,1);
    uint8_t *src=calloc(800*600,4);
    for (int i=0;i<800*600;++i) src[4*i+(i/800<90)]=255;
    shot_down(s,(ShotPoint){100,30},0);
    shot_up(s,(ShotPoint){300,150});
    shot_key(s,'R',0);
    shot_down(s,(ShotPoint){110,40},0);
    shot_up(s,(ShotPoint){280,130});
    size_t length=0;
    uint8_t *png=render_png(s,src,&length);
    assert(png && length>8);
    int w=0,h=0;
    uint8_t *data=win_shot_decode(png,length,&w,&h);
    assert(data && w==200 && h==120);
    assert(data[4*(10*200+40)+2]>220);
    assert(data[4*(20*200+40)+1]>220 && data[4*(90*200+40)]>220);
    assert(data[3]==255 && !src[3]);
    free(data); free(png); free(src);
    shot_source(s,SH_HISTORY,5120,128);
    src=calloc(5120*128,4);
    src[3]=96;
    png=render_png(s,src,&length);
    data=win_shot_decode(png,length,&w,&h);
    assert(data && w==5120 && h==128 && data[3]==96);
    free(data); free(png); free(src); free(s);
    GdiplusShutdown(token);
}
