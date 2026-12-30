// Exercise the actual WIC and GDI+ code on a memory bitmap, no screen access.
#define win_publish_image test_publish_image
#include "../../platform/win/win_shot.c"
#undef win_publish_image
#include <assert.h>

const wchar_t *ct_workspace_init(uint64_t key, uint32_t http_window) { (void)key; (void)http_window; return NULL; }
void ct_workspace_allow_foreground(void) {}
void ct_workspace_pump(BOOL active) { (void)active; }
BOOL ct_is_workspace(void) { return FALSE; }
void ct_workspace_reveal(HWND h) { (void)h; }
uint8_t *win_shot_window(HWND target, DWORD pid, int *w, int *h) {
    (void)target; (void)pid; (void)w; (void)h;
    abort();
}

// Simulate a busy clipboard, then accept the retry without touching the user's clipboard.
static int writes;
uint32_t test_publish_image(const uint8_t *png, uint64_t len, const uint8_t *pixels, UINT w, UINT h) {
    assert(pixels && png && len>8 && w==200 && h==120);
    return ++writes==2;
}

static void check_mosaic(const uint8_t *data) {
    // A red line on green crosses the tile. Neither the line nor the source
    // underneath may remain intact. The line outside the mask stays sharp.
    const uint8_t *p=data+4*(10*200+25);
    assert(p[2]>5 && p[2]<200 && p[3]==255);
    assert(!memcmp(p,data+4*(5*200+25),4));
    assert(data[4*(10*200+150)+2]>220);
}

static void repeat_overlay(const uint8_t *input,size_t length) {
    DWORD warm=0;
    writes=0;
    for (int i=0;i<12;i++) {
        assert(ct_shot_begin(input,length));
        HWND overlay=current->hwnd;
        if (!i) {
            Shot *s=&current->ui;
            ShotRect box=sh_display(s);
            SendMessageW(overlay,WM_KEYDOWN,'M',0);
            sh_action(s,SH_COLOR);
            LPARAM pt=MAKELPARAM((int)box.x+25,(int)box.y+10);
            SendMessageW(overlay,WM_LBUTTONDOWN,0,pt);
            SendMessageW(overlay,WM_LBUTTONUP,0,pt);
            UpdateWindow(overlay);
            assert(current->mosaic);
            check_mosaic(current->mosaic);
        }
        SendMessageW(overlay,WM_KEYDOWN,'B',0);
        if (!i) {
            assert(pins);
            check_mosaic(pins->pixels);
            puts("OK: Windows mosaic preview and pin");
        }
        assert(!ct_shot_active() && pins && IsWindowVisible(pins->hwnd) && !writes);
        assert(GetWindowLongPtrW(pins->hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST);
        UpdateWindow(pins->hwnd);
    }
    HWND first=pins->hwnd, second=pins->next->hwnd;
    RECT r;
    GetWindowRect(first,&r);
    SendMessageW(first,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),MAKELPARAM(r.left+5,r.top+5));
    assert(pins->scale>1 && pins->next->scale==1);
    SendMessageW(first,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(5,5));
    SendMessageW(first,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(45,45));
    SendMessageW(first,WM_LBUTTONUP,0,MAKELPARAM(5,5));
    RECT moved;
    GetWindowRect(first,&moved);
    assert(moved.left>r.left && moved.right-moved.left>r.right-r.left);
    SendMessageW(first,WM_LBUTTONDBLCLK,0,0);
    assert(!IsWindow(first) && pins->hwnd==second && IsWindowVisible(second));
    int remaining=0;
    while (pins) { assert(DestroyWindow(pins->hwnd)); remaining++; }
    assert(remaining==11 && !writes);
    puts("OK: 12 Windows pins, topmost, drag, zoom and independent close");
    for (int i=0;i<20;i++) {
        assert(ct_shot_begin(input,length) && ct_shot_active());
        HWND h=current->hwnd;
        Shot *s=&current->ui;
        assert(s->source==SH_HISTORY && IsWindowVisible(h));
        ShotRect r=sh_display(s);
        SendMessageW(h,WM_KEYDOWN,'R',0);
        SendMessageW(h,WM_LBUTTONDOWN,0,MAKELPARAM((int)r.x+15,(int)r.y+15));
        SendMessageW(h,WM_LBUTTONUP,0,MAKELPARAM((int)r.x+80,(int)r.y+50));
        SendMessageW(h,WM_RBUTTONDOWN,0,0);
        assert(ct_shot_active() && s->count==1 && !s->tool && s->notice);
        writes=0;
        if (i%2) {
            SendMessageW(h,WM_KEYDOWN,VK_TAB,0);
            SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
            assert(ct_shot_active() && s->hidden && s->notice && s->count==1 && writes==1);
            UpdateWindow(h);
            SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
            assert(writes==2);
        } else {
            SendMessageW(h,WM_KEYDOWN,VK_ESCAPE,0);
            assert(!writes);
        }
        assert(!ct_shot_active() && !IsWindow(h));
        if (i==3) warm=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    }
    assert(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=warm+2);
}

static uint8_t *render_png(Shot *s, uint8_t *src, size_t *length) {
    uint8_t *pixels=render_pixels(s,src);
    assert(pixels);
    uint8_t *png=win_shot_encode(pixels,s->crop.w,s->crop.h,length);
    free(pixels);
    return png;
}

static void check_text_background(WinShot *win) {
    RECT r;
    POINT pos={0};
    GetClientRect(win->edit,&r);
    MapWindowPoints(win->edit,win->hwnd,&pos,1);
    uint8_t *bits=NULL;
    HBITMAP image=bitmap(r.right,r.bottom,&bits);
    HDC dc=CreateCompatibleDC(NULL);
    HGDIOBJ old=SelectObject(dc,image);
    assert(image && dc && old && !(GetWindowLongW(win->edit,GWL_STYLE)&WS_BORDER));
    assert(GetWindowLongW(win->edit,GWL_EXSTYLE)&WS_EX_TRANSPARENT);
    assert(SendMessageW(win->edit,EM_GETTEXTMODE,0,0)&TM_PLAINTEXT);
    COLORREF sample=RGB(17,133,219);
    assert(SetPixel(win->dc,pos.x+1,pos.y+1,sample)==sample);
    assert(SetPixel(win->dc,pos.x+r.right-9,pos.y+9,sample)==sample);
    SendMessageW(win->edit,WM_PRINTCLIENT,(WPARAM)dc,PRF_CLIENT|PRF_ERASEBKGND);
    assert(GetPixel(dc,1,1)==sample);
    assert(GetPixel(dc,r.right-9,9)==sample);
    SelectObject(dc,old);
    DeleteObject(image);
    DeleteDC(dc);
}

static void type_text(WinShot *win) {
    Shot *s=&win->ui;
    act(win,shot_key(s,'T',0));
    act(win,shot_down(s,(ShotPoint){130,60},0));
    assert(win->edit && s->editing);
    SendMessageW(win->edit,WM_CHAR,'T',0);
    assert(s->tool==SH_TEXT && GetWindowTextLengthW(win->edit)==1);
    check_text_background(win);
    SetWindowTextW(win->edit,L"First\r\nSecond");
    check_text_background(win);
    SetWindowTextW(win->edit,L"T");
    check_text_background(win);
    win->composing=1;
    act(win,SH_CONFIRM);
    assert(s->count==1 && s->editing && s->notice);
    win->composing=0;
    SendMessageW(win->edit,WM_KEYDOWN,VK_ESCAPE,0);
    assert(!win->edit && !s->editing && s->count==1);
    act(win,shot_down(s,(ShotPoint){130,60},0));
    SetWindowTextW(win->edit,L"Test\r\n文字 A");
    SendMessageW(win->edit,WM_KEYDOWN,VK_RETURN,0);
    assert(!win->edit && !s->editing && s->count==2 && s->marks[1].tool==SH_TEXT);
}

int main(int argc,char **argv) {
    int overlay=argc==2 && !strcmp(argv[1],"--overlay");
    assert(argc==1 || overlay);
    ULONG_PTR token=0;
    GpStart start={1,NULL,FALSE,FALSE};
    assert(!GdiplusStartup(&token,&start,NULL));
    WinShot *win=calloc(1,sizeof(*win));
    Shot *s=&win->ui;
    // Use a hidden parent so the actual Rich Edit control and keyboard path run.
    WNDCLASSW wc={0};
    wc.lpfnWndProc=shot_proc;
    wc.hInstance=GetModuleHandleW(NULL);
    wc.lpszClassName=L"ShotTest";
    assert(RegisterClassW(&wc));
    // Cancel before publication, then allow the worker to release its
    // last reference. No real screen capture or global hotkey is required.
    WinShot *waiting=calloc(1,sizeof(*waiting));
    WindowFrame *first=calloc(1,sizeof(*first));
    first->refs=2;
    waiting->first=first;
    waiting->hwnd=CreateWindowExW(0,wc.lpszClassName,L"",WS_POPUP,0,0,1,1,NULL,NULL,wc.hInstance,NULL);
    assert(waiting->hwnd);
    current=waiting;
    SetWindowLongPtrW(waiting->hwnd,GWLP_USERDATA,(LONG_PTR)waiting);
    SendMessageW(waiting->hwnd,WM_HOTKEY,2,0);
    assert(!ct_shot_active() && first->refs==1);
    release_frame(first);

    win->hwnd=CreateWindowExW(0,wc.lpszClassName,L"",WS_POPUP,0,0,800,600,NULL,NULL,wc.hInstance,NULL);
    win->dc=CreateCompatibleDC(NULL);
    assert(win->hwnd && win->dc);
    uint8_t *preview=NULL;
    win->buffer=bitmap(800,600,&preview);
    assert(win->buffer);
    win->old=SelectObject(win->dc,win->buffer);
    SetWindowLongPtrW(win->hwnd,GWLP_USERDATA,(LONG_PTR)win);
    shot_init(s,800,600,1);
    uint8_t *src=calloc(800*600,4);
    for (int i=0;i<800*600;++i) src[4*i+(i/800<90)]=255;
    shot_down(s,(ShotPoint){100,30},0);
    shot_up(s,(ShotPoint){300,150});
    assert(s->tool==SH_RECT);
    SendMessageW(win->hwnd,WM_KEYDOWN,VK_SPACE,0);
    assert(s->space && shot_down(s,(ShotPoint){160,60},0)==SH_STAY && s->drag==SH_MOVE);
    SendMessageW(win->hwnd,WM_KEYUP,VK_SPACE,0);
    shot_up(s,(ShotPoint){160,60});
    assert(!s->space && !s->count && s->tool==SH_RECT);
    shot_down(s,(ShotPoint){110,40},0);
    shot_up(s,(ShotPoint){280,130});
    type_text(win);
    SendMessageW(win->hwnd,WM_KEYDOWN,'F',0);
    SendMessageW(win->hwnd,WM_RBUTTONDOWN,0,0);
    assert(s->selected && !s->tool && s->count==2);
    size_t length=0;
    uint8_t *png=render_png(s,src,&length);
    assert(png && length>8);
    int w=0,h=0;
    uint8_t *data=win_shot_decode(png,length,&w,&h);
    assert(data && w==200 && h==120);
    assert(data[4*(10*200+40)+2]>220);
    assert(data[4*(20*200+40)+1]>220 && data[4*(90*200+40)]>220);
    int top=0,bottom=0;
    for (int y=30;y<90;++y) for (int x=30;x<165;++x) {
        if (data[4*(y*200+x)+2]>180) { if (y<55) ++top; else ++bottom; }
    }
    assert(top>10 && bottom>10);
    assert(data[4*(40*200+155)+1]>220 && data[4*(80*200+155)+0]>220);
    assert(data[3]==255 && !src[3]);
    shot_key(s,'M',0);
    shot_down(s,(ShotPoint){120,34},0);
    shot_up(s,(ShotPoint){163,58});
    size_t masked_length=0;
    uint8_t *masked=render_png(s,src,&masked_length);
    uint8_t *result=win_shot_decode(masked,masked_length,&w,&h);
    assert(result && w==200 && h==120);
    check_mosaic(result);
    free(result); free(masked);
    shot_key(s,'Z',1);
    result=render_pixels(s,src);
    assert(result && !memcmp(result,data,200*120*4));
    free(result);
    puts("OK: Windows mosaic on annotations, PNG and undo");
    if (overlay) repeat_overlay(png,length);
    free(data); free(png); free(src);
    shot_source(s,SH_HISTORY,5120,128);
    src=calloc(5120*128,4);
    src[3]=96;
    png=render_png(s,src,&length);
    data=win_shot_decode(png,length,&w,&h);
    assert(data && w==5120 && h==128 && data[3]==96);
    free(data); free(png); free(src);
    shot_source(s,SH_HISTORY,800,600);
    src=calloc(800*600,4);
    shot_key(s,'T',0);
    assert(shot_down(s,(ShotPoint){200,200},0)==SH_EDIT);
    assert(sh_commit_text(s,L"PNG",3,60,30));
    data=render_pixels(s,src);
    assert(data && !data[3]);
    int alpha=0;
    for (int i=0;i<800*600;++i) if (data[4*i+3]>180) ++alpha;
    assert(alpha>10);
    free(data); free(src);
    finish(win,0);
    GdiplusShutdown(token);
    if (overlay) puts("OK: 20 Windows overlay sessions including retry and GDI cleanup");
}
