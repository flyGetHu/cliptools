#include "win_shot.h"
#include "../shot.h"
#include "shot_damage.h"
#include <windowsx.h>
#include <richedit.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <stdio.h>

// The Windows SDK ships C++ GDI+ headers. Use the flat GDI+ ABI in the C23 host.
typedef struct { UINT version; void *callback; BOOL no_thread, no_codecs; } GpStart;
typedef struct GpGraphics GpGraphics;
typedef struct GpBitmap GpBitmap;
typedef struct GpPen GpPen;
typedef struct GpBrush GpBrush;
typedef struct GpPath GpPath;
typedef struct GpFont GpFont;
typedef struct GpFontFamily GpFontFamily;
extern int WINAPI GdiplusStartup(ULONG_PTR *,const GpStart *,void *);
extern void WINAPI GdiplusShutdown(ULONG_PTR);
extern int WINAPI GdipCreateBitmapFromScan0(int,int,int,int,BYTE *,GpBitmap **);
extern int WINAPI GdipDisposeImage(GpBitmap *);
extern int WINAPI GdipCreateFromHDC(HDC,GpGraphics **);
extern int WINAPI GdipGetImageGraphicsContext(GpBitmap *,GpGraphics **);
extern int WINAPI GdipDrawImageRect(GpGraphics *,GpBitmap *,float,float,float,float);
extern int WINAPI GdipDeleteGraphics(GpGraphics *);
extern int WINAPI GdipSetSmoothingMode(GpGraphics *,int);
extern int WINAPI GdipSetClipRect(GpGraphics *,float,float,float,float,int);
extern int WINAPI GdipSetClipHrgn(GpGraphics *,HRGN,int);
extern int WINAPI GdipResetClip(GpGraphics *);
extern int WINAPI GdipCreatePen1(UINT,float,int,GpPen **);
extern int WINAPI GdipSetPenLineJoin(GpPen *,int);
extern int WINAPI GdipSetPenStartCap(GpPen *,int);
extern int WINAPI GdipSetPenEndCap(GpPen *,int);
extern int WINAPI GdipDeletePen(GpPen *);
extern int WINAPI GdipDrawLines(GpGraphics *,GpPen *,const ShotPoint *,int);
extern int WINAPI GdipCreateSolidFill(UINT,GpBrush **);
extern int WINAPI GdipDeleteBrush(GpBrush *);
extern int WINAPI GdipFillRectangle(GpGraphics *,GpBrush *,float,float,float,float);
extern int WINAPI GdipFillEllipse(GpGraphics *,GpBrush *,float,float,float,float);
extern int WINAPI GdipFillPolygon(GpGraphics *,GpBrush *,const ShotPoint *,int,int);
extern int WINAPI GdipCreatePath(int,GpPath **);
extern int WINAPI GdipDeletePath(GpPath *);
extern int WINAPI GdipAddPathArc(GpPath *,float,float,float,float,float,float);
extern int WINAPI GdipClosePathFigure(GpPath *);
extern int WINAPI GdipFillPath(GpGraphics *,GpBrush *,GpPath *);
extern int WINAPI GdipGetDC(GpGraphics *,HDC *);
extern int WINAPI GdipReleaseDC(GpGraphics *,HDC);
extern int WINAPI GdipCreateFontFamilyFromName(const WCHAR *,void *,GpFontFamily **);
extern int WINAPI GdipGetGenericFontFamilySansSerif(GpFontFamily **);
extern int WINAPI GdipDeleteFontFamily(GpFontFamily *);
extern int WINAPI GdipCreateFont(const GpFontFamily *,float,int,int,GpFont **);
extern int WINAPI GdipDeleteFont(GpFont *);
extern int WINAPI GdipSetTextRenderingHint(GpGraphics *,int);
extern int WINAPI GdipDrawString(GpGraphics *,const WCHAR *,int,const GpFont *,const ShotRect *,const void *,const GpBrush *);
extern int WINAPI GdipMeasureString(GpGraphics *,const WCHAR *,int,const GpFont *,const ShotRect *,const void *,ShotRect *,int *,int *);
enum { SH_ARGB=0x26200a, SH_PIXEL=2, SH_ROUND=2, SH_SMOOTH=4 };

typedef struct { GpGraphics *g; int failed; HRGN dirty; } ShCanvas;
static void sh_push_clip(ShCanvas *c, ShotRect r) {
    GdipSetClipRect(c->g,r.x,r.y,r.w,r.h,1); // intersect the paint region
}
static void sh_pop_clip(ShCanvas *c) {
    if (c->dirty) GdipSetClipHrgn(c->g,c->dirty,0);
    else GdipResetClip(c->g);
}
static void sh_fill(ShCanvas *c, ShotRect r, float rad, unsigned color) {
    if (r.w<=0 || r.h<=0) return;
    GpBrush *brush=NULL;
    if (GdipCreateSolidFill(color,&brush)) { c->failed=1; return; }
    float d=2*rad, x=r.x+r.w-d, y=r.y+r.h-d;
    if (d<=0) c->failed|=GdipFillRectangle(c->g,brush,r.x,r.y,r.w,r.h);
    else if (r.w==d && r.h==d) c->failed|=GdipFillEllipse(c->g,brush,r.x,r.y,d,d);
    else {
        GpPath *path=NULL;
        if (!GdipCreatePath(0,&path)) {
            GdipAddPathArc(path,r.x,r.y,d,d,180,90);
            GdipAddPathArc(path,x,r.y,d,d,270,90);
            GdipAddPathArc(path,x,y,d,d,0,90);
            GdipAddPathArc(path,r.x,y,d,d,90,90);
            GdipClosePathFigure(path);
            c->failed|=GdipFillPath(c->g,brush,path);
            GdipDeletePath(path);
        } else c->failed=1;
    }
    GdipDeleteBrush(brush);
}
static void sh_path(ShCanvas *c, const ShotPoint *p, unsigned n, float w, unsigned color, int fill) {
    if (fill) {
        GpBrush *brush=NULL;
        if (GdipCreateSolidFill(color,&brush)) { c->failed=1; return; }
        c->failed|=GdipFillPolygon(c->g,brush,p,n,0);
        GdipDeleteBrush(brush);
    } else {
        GpPen *pen=NULL;
        if (GdipCreatePen1(color,w,SH_PIXEL,&pen)) { c->failed=1; return; }
        GdipSetPenLineJoin(pen,SH_ROUND);
        GdipSetPenStartCap(pen,SH_ROUND);
        GdipSetPenEndCap(pen,SH_ROUND);
        c->failed|=GdipDrawLines(c->g,pen,p,n);
        GdipDeletePen(pen);
    }
}
static void sh_label(ShCanvas *c, ShotRect r, const char *text, float size) {
    wchar_t title[128];
    if (!MultiByteToWideChar(CP_UTF8,0,text,-1,title,128)) return;
    HDC dc=NULL;
    if (GdipGetDC(c->g,&dc)) return;
    RECT rect={(LONG)r.x,(LONG)r.y,(LONG)(r.x+r.w),(LONG)(r.y+r.h)};
    HFONT font=CreateFontW(-(int)roundf(size),0,0,0,FW_MEDIUM,0,0,0,DEFAULT_CHARSET,
                           0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
    int saved=SaveDC(dc);
    if (font) SelectObject(dc,font);
    SetTextColor(dc,RGB(255,255,255));
    SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,title,-1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    RestoreDC(dc,saved);
    DeleteObject(font);
    GdipReleaseDC(c->g,dc);
}
static GpFont *text_font(float size) {
    GpFontFamily *family=NULL;
    GpFont *font=NULL;
    if (GdipCreateFontFamilyFromName(L"Microsoft YaHei UI",NULL,&family) &&
        GdipCreateFontFamilyFromName(L"Segoe UI",NULL,&family) &&
        GdipGetGenericFontFamilySansSerif(&family)) return NULL;
    GdipCreateFont(family,size,0,SH_PIXEL,&font);
    GdipDeleteFontFamily(family);
    return font;
}
// Use GDI+ to preserve the alpha channel of transparent PNGs.
static void sh_text(ShCanvas *c, ShotPoint p, const uint16_t *text, unsigned n, float size, unsigned color) {
    GpFont *font=text_font(size);
    GpBrush *brush=NULL;
    ShotRect origin={p.x,p.y,0,0};
    if (!font || GdipCreateSolidFill(color,&brush)) c->failed=1;
    else {
        GdipSetTextRenderingHint(c->g,4); // grayscale anti-aliasing
        c->failed|=GdipDrawString(c->g,text,n,font,&origin,NULL,brush);
        GdipDeleteBrush(brush);
    }
    if (font) GdipDeleteFont(font);
}
#include "../shot_draw.h"

typedef struct {
    volatile LONG refs, done;
    HWND window;
    DWORD pid;
    HBITMAP desktop;
    RECT monitor;
    uint8_t *pixels;
    int width, height;
} WindowFrame;
typedef struct {
    Shot ui;
    ULONG_PTR token;
    RECT monitor;
    HWND hwnd, previous;
    HBITMAP desktop, buffer;
    HDC dc;
    HGDIOBJ old;
    uint8_t *screen, *picture, *mosaic;
    unsigned mosaic_revision;
    DWORD owners[256];
    WindowFrame *pending, *first;
    int saving;
    HMODULE rich_edit;
    HWND edit;
    WNDPROC edit_proc;
    HFONT edit_font;
    int composing;
} WinShot;
static WinShot *current;

static void release_frame(WindowFrame *job) {
    if (job && InterlockedDecrement(&job->refs)==0) {
        if (job->desktop) DeleteObject(job->desktop);
        else free(job->pixels);
        free(job);
    }
}
static DWORD WINAPI capture_window(void *ptr) {
    WindowFrame *job=ptr;
    job->pixels=win_shot_window(job->window,job->pid,&job->width,&job->height);
    InterlockedExchange(&job->done,1);
    release_frame(job);
    return 0;
}
static void request_window(WinShot *win) {
    Shot *s=&win->ui;
    s->notice="无法获取此窗口，请重新选择或拖动框选";
    WindowFrame *job=calloc(1,sizeof(*job));
    if (!job) return;
    job->refs=2;
    job->window=(HWND)s->candidate;
    for (unsigned i=0;i<s->window_count;i++)
        if (s->windows[i].id==s->candidate) job->pid=win->owners[i];
    if (!SetTimer(win->hwnd,1,16,NULL)) { free(job); return; }
    HANDLE thread=CreateThread(NULL,0,capture_window,job,0,NULL);
    if (!thread) { KillTimer(win->hwnd,1); free(job); return; }
    CloseHandle(thread);
    win->pending=job;
    s->notice="正在获取窗口…";
}
static void take_window(WinShot *win) {
    WindowFrame *job=win->pending;
    if (!job || !InterlockedCompareExchange(&job->done,0,0)) return;
    KillTimer(win->hwnd,1);
    win->pending=NULL;
    if (job->pixels) {
        win->picture=job->pixels; job->pixels=NULL;
        shot_source(&win->ui,SH_WINDOW,job->width,job->height);
    } else win->ui.notice="无法获取此窗口，请重新选择或拖动框选";
    release_frame(job);
    InvalidateRect(win->hwnd,NULL,FALSE);
}
static BOOL CALLBACK enum_target(HWND h, LPARAM data) {
    WinShot *win=(WinShot *)data;
    DWORD cloaked=0,pid=0;
    RECT r;
    if (!IsWindowVisible(h) || IsIconic(h) || h==GetShellWindow() ||
        !GetWindowThreadProcessId(h,&pid) || pid==GetCurrentProcessId() ||
        (GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TRANSPARENT)) return TRUE;
    if (SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof cloaked)) && cloaked) return TRUE;
    if (FAILED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof r)) && !GetWindowRect(h,&r)) return TRUE;
    unsigned index=win->ui.window_count;
    shot_target(&win->ui,(uintptr_t)h,(ShotRect){r.left-win->monitor.left,r.top-win->monitor.top,r.right-r.left,r.bottom-r.top});
    if (win->ui.window_count>index) win->owners[index]=pid;
    return win->ui.window_count<256;
}
static HBITMAP bitmap(int w, int h, uint8_t **pixels) {
    BITMAPINFO info={0};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=w;
    info.bmiHeader.biHeight=-h;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    return CreateDIBSection(NULL,&info,DIB_RGB_COLORS,(void **)pixels,NULL,0);
}
// The worker owns its bitmap until publication. It never accesses the
// overlay, which can be destroyed immediately by Escape or a display change.
static DWORD WINAPI freeze(void *ptr) {
    WindowFrame *job=ptr;
    DwmFlush();
    HDC src=GetDC(NULL);
    if (!src) goto done;
    HDC temp=CreateCompatibleDC(src);
    job->desktop=bitmap(job->width,job->height,&job->pixels);
    HGDIOBJ old=temp && job->desktop ? SelectObject(temp,job->desktop) : NULL;
    int ok=old && BitBlt(temp,0,0,job->width,job->height,src,job->monitor.left,job->monitor.top,SRCCOPY|CAPTUREBLT);
    if (old) SelectObject(temp,old);
    if (temp) DeleteDC(temp);
    ReleaseDC(NULL,src);
    GdiFlush();
    if (!ok) job->pixels=NULL;
done:
    InterlockedExchange(&job->done,1);
    PostMessageW(job->window,WM_APP+2,0,0);
    release_frame(job);
    return 0;
}
// Export never samples the overlay, toolbar or the scaled preview.
static int render_vectors(void *pixels, const Shot *s, unsigned start, unsigned end) {
    int w=s->crop.w, h=s->crop.h;
    GpBitmap *image=NULL;
    ShCanvas c={0};
    if (GdipCreateBitmapFromScan0(w,h,w*4,SH_ARGB,pixels,&image)) return 0;
    int ok=!GdipGetImageGraphicsContext(image,&c.g);
    if (ok) {
        GdipSetSmoothingMode(c.g,SH_SMOOTH);
        sh_marks(&c,s,start,end,-s->crop.x,-s->crop.y,1);
        GdipDeleteGraphics(c.g);
        ok=!c.failed;
    }
    GdipDisposeImage(image);
    return ok;
}
static uint8_t *render_layers(const Shot *s, const uint8_t *src, unsigned end) {
    int w=s->crop.w,h=s->crop.h;
    if (!s->selected || !src || !shot_valid(w,h) || s->crop.x<0 || s->crop.y<0 ||
        s->crop.x+w>s->iw || s->crop.y+h>s->ih) return NULL;
    uint8_t *pixels=malloc((size_t)w*h*4);
    if (!pixels) return NULL;
    for (int y=0;y<h;y++) {
        uint8_t *row=pixels+(size_t)y*w*4;
        const uint8_t *start=src+((size_t)(y+(int)s->crop.y)*s->iw+(int)s->crop.x)*4;
        memcpy(row,start,w*4);
        if (s->source==SH_DESKTOP) for (int i=3;i<w*4;i+=4) row[i]=255;
    }
    ShotRaster raster={pixels,(size_t)w*4,0};
    if (!sh_rasterize(raster,s,end,render_vectors,pixels)) { free(pixels); return NULL; }
    return pixels;
}
static uint8_t *render_pixels(const Shot *s, const uint8_t *src) {
    return render_layers(s,src,s->count);
}

static void move_pointer(WinShot *win, ShotPoint p) {
    Shot *s=&win->ui;
    ShotRect before=s->crop, areas[7];
    ShotPoint mouse=s->mouse, last=s->used?s->points[s->used-1]:mouse;
    unsigned revision=s->mosaic_revision;
    if (!shot_move(s,p)) return;
    int count=shot_motion_damage(s,before,mouse,last,areas);
    if (revision!=s->mosaic_revision && s->drag==SH_INK) {
        ShotRaster raster={win->mosaic,(size_t)s->crop.w*4,0};
        if (win->mosaic_revision==revision && shot_extend_brush(raster,s,revision))
            win->mosaic_revision=s->mosaic_revision;
        else count=0;
    }
    HWND hwnd=win->hwnd;
    if (!count) InvalidateRect(hwnd,NULL,FALSE);
    for (int i=0;i<count;i++) {
        ShotRect r=areas[i];
        RECT box={(LONG)floorf(r.x),(LONG)floorf(r.y),(LONG)ceilf(r.x+r.w),(LONG)ceilf(r.y+r.h)};
        InvalidateRect(hwnd,&box,FALSE);
    }
}

static void paint(WinShot *win, HDC dest, HRGN dirty) {
    Shot *s=&win->ui;
    unsigned end=sh_mosaic_end(s);
    if (win->mosaic_revision!=s->mosaic_revision) {
        free(win->mosaic);
        win->mosaic=NULL;
        win->mosaic_revision=s->mosaic_revision;
    }
    if (end && !win->mosaic)
        win->mosaic=render_layers(s,win->picture ? win->picture : win->screen,end);
    // BeginPaint clips the destination only. Clip the retained back buffer
    // too, otherwise even a one-pixel resize blends the entire monitor.
    if (dirty && SelectClipRgn(win->dc,dirty)==ERROR) dirty=NULL;
    if (!win->picture) {
        HDC temp=CreateCompatibleDC(dest);
        HGDIOBJ old=SelectObject(temp,win->desktop);
        BitBlt(win->dc,0,0,s->width,s->height,temp,0,0,SRCCOPY);
        SelectObject(temp,old);
        DeleteDC(temp);
    } else {
        RECT r={0,0,s->width,s->height};
        SetDCBrushColor(win->dc,RGB(19,23,30));
        FillRect(win->dc,&r,GetStockObject(DC_BRUSH));
    }
    ShCanvas c={0};
    if (!GdipCreateFromHDC(win->dc,&c.g)) {
        if (dirty && GdipSetClipHrgn(c.g,dirty,0)) {
            // Restore the full background before blending without a clip.
            GdipDeleteGraphics(c.g);
            SelectClipRgn(win->dc,NULL);
            paint(win,dest,NULL);
            return;
        }
        c.dirty=dirty;
        int failed=end && !win->mosaic;
        uint8_t *pixels=end ? win->mosaic : win->picture;
        if (pixels) {
            GpBitmap *image=NULL;
            ShotRect r=sh_display(s);
            int w=s->crop.w, h=s->crop.h;
            if (!GdipCreateBitmapFromScan0(w,h,w*4,SH_ARGB,pixels,&image)) {
                failed=GdipDrawImageRect(c.g,image,r.x,r.y,r.w,r.h);
                GdipDisposeImage(image);
            } else failed=1;
        }
        GdipSetSmoothingMode(c.g,SH_SMOOTH);
        if (failed && end) sh_fill(&c,sh_display(s),0,0xff202020);
        sh_overlay(&c,s);
        if (failed && end) sh_preview_error(&c,s);
        GdipDeleteGraphics(c.g);
    }
    if (dirty) SelectClipRgn(win->dc,NULL);
    BitBlt(dest,0,0,s->width,s->height,win->dc,0,0,SRCCOPY);
}

// Each popup owns only the annotated crop. No capture DC or GDI+ session survives.
typedef struct WinPin {
    struct WinPin *next;
    HWND hwnd;
    uint8_t *pixels;
    int w,h,wheel;
    float scale;
    ShotPoint base;
    POINT drag;
} WinPin;
static WinPin *pins;

static void pin_zoom(WinPin *pin, float scale, POINT point) {
    RECT r;
    if (!GetWindowRect(pin->hwnd,&r)) return;
    ShotRect f=sh_pin_frame((ShotRect){r.left,r.top,r.right-r.left,r.bottom-r.top},
                            pin->base,(ShotPoint){point.x,point.y},scale);
    pin->scale=scale;
    SetWindowPos(pin->hwnd,HWND_TOPMOST,f.x,f.y,f.w,f.h,SWP_NOACTIVATE);
}
static void pin_menu(WinPin *pin, POINT point) {
    HWND hwnd=pin->hwnd;
    HMENU menu=CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu,MF_STRING,1,L"复制图片");
    AppendMenuW(menu,MF_STRING,2,L"恢复初始大小");
    AppendMenuW(menu,MF_SEPARATOR,0,NULL);
    AppendMenuW(menu,MF_STRING,3,L"关闭贴图");
    if (pins && pins->next) AppendMenuW(menu,MF_STRING,4,L"关闭全部贴图");
    int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,point.x,point.y,0,hwnd,NULL);
    DestroyMenu(menu);
    if ((WinPin *)GetWindowLongPtrW(hwnd,GWLP_USERDATA)!=pin) return;
    if (cmd==1) {
        size_t length=0;
        uint8_t *png=win_shot_encode(pin->pixels,pin->w,pin->h,&length);
        if (!png || !win_publish_image(png,length,pin->pixels,pin->w,pin->h)) MessageBeep(MB_ICONWARNING);
        free(png);
    } else if (cmd==2) {
        RECT r;
        GetWindowRect(hwnd,&r);
        pin_zoom(pin,1,(POINT){(r.left+r.right)/2,(r.top+r.bottom)/2});
    } else if (cmd==3) DestroyWindow(hwnd);
    else if (cmd==4) {
        while (pins && DestroyWindow(pins->hwnd)) {}
    }
}
static LRESULT CALLBACK pin_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    WinPin *pin=(WinPin *)GetWindowLongPtrW(hwnd,GWLP_USERDATA);
    if (!pin) return DefWindowProcW(hwnd,msg,wp,lp);
    POINT p={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc=BeginPaint(hwnd,&ps);
            RECT r;
            GetClientRect(hwnd,&r);
            BITMAPINFO info={0};
            info.bmiHeader=(BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER),pin->w,-pin->h,1,32,BI_RGB,0,0,0,0,0};
            SetStretchBltMode(dc,HALFTONE);
            SetBrushOrgEx(dc,0,0,NULL);
            StretchDIBits(dc,0,0,r.right,r.bottom,0,0,pin->w,pin->h,pin->pixels,&info,DIB_RGB_COLORS,SRCCOPY);
            FrameRect(dc,&r,(HBRUSH)GetStockObject(GRAY_BRUSH));
            EndPaint(hwnd,&ps);
            return 0;
        }
        case WM_LBUTTONDOWN:
            pin->drag=p;
            SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
            SetCapture(hwnd);
            return 0;
        case WM_MOUSEMOVE:
            if (GetCapture()==hwnd && (wp&MK_LBUTTON)) {
                ClientToScreen(hwnd,&p);
                SetWindowPos(hwnd,NULL,p.x-pin->drag.x,p.y-pin->drag.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (GetCapture()==hwnd) ReleaseCapture();
            return 0;
        case WM_LBUTTONDBLCLK: DestroyWindow(hwnd); return 0;
        case WM_MOUSEWHEEL:
            pin->wheel+=GET_WHEEL_DELTA_WPARAM(wp);
            if (abs(pin->wheel)>=WHEEL_DELTA) {
                float scale=sh_pin_scale(pin->scale,pin->wheel);
                pin->wheel%=WHEEL_DELTA;
                pin_zoom(pin,scale,p);
            }
            return 0;
        case WM_RBUTTONUP:
            ClientToScreen(hwnd,&p);
            pin_menu(pin,p);
            return 0;
        case WM_NCDESTROY: {
            WinPin **link=&pins;
            while (*link && *link!=pin) link=&(*link)->next;
            if (*link) *link=pin->next;
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
            free(pin->pixels);
            free(pin);
            break;
        }
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
static int pin_shot(WinShot *win, uint8_t *pixels) {
    WNDCLASSW wc={0};
    wc.style=CS_DBLCLKS|CS_HREDRAW|CS_VREDRAW;
    wc.lpfnWndProc=pin_proc;
    wc.hInstance=GetModuleHandleW(NULL);
    wc.hCursor=LoadCursorW(NULL,IDC_SIZEALL);
    wc.lpszClassName=L"CliptoolsPin";
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return 0;
    WinPin *pin=calloc(1,sizeof(*pin));
    if (!pin) return 0;
    ShotRect r=sh_display(&win->ui);
    pin->base=(ShotPoint){fmaxf(1,roundf(r.w)),fmaxf(1,roundf(r.h))};
    pin->hwnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,wc.lpszClassName,L"贴图",WS_POPUP,
        win->monitor.left+r.x,win->monitor.top+r.y,pin->base.x,pin->base.y,NULL,NULL,wc.hInstance,NULL);
    if (!pin->hwnd) { free(pin); return 0; }
    pin->pixels=pixels;
    pin->w=win->ui.crop.w;
    pin->h=win->ui.crop.h;
    pin->scale=1;
    pin->next=pins;
    pins=pin;
    SetWindowLongPtrW(pin->hwnd,GWLP_USERDATA,(LONG_PTR)pin);
    ShowWindow(pin->hwnd,SW_SHOWNOACTIVATE);
    return 1;
}

static int save_png(const wchar_t *path, const uint8_t *bytes, size_t length) {
    wchar_t temp[32768];
    if (swprintf(temp,32768,L"%ls.%lu.%llu.tmp",path,GetCurrentProcessId(),GetTickCount64())<0) return 0;
    HANDLE file=CreateFileW(temp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if (file==INVALID_HANDLE_VALUE) return 0;
    DWORD done=0;
    int ok=length<=MAXDWORD && WriteFile(file,bytes,(DWORD)length,&done,NULL) && done==length && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileExW(temp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return 1;
    DeleteFileW(temp);
    return 0;
}
static void dispose(WinShot *win) {
    release_frame(win->first);
    release_frame(win->pending);
    if (win->edit_font) DeleteObject(win->edit_font);
    if (win->old) SelectObject(win->dc,win->old);
    if (win->dc) DeleteDC(win->dc);
    if (win->buffer) DeleteObject(win->buffer);
    if (win->desktop) DeleteObject(win->desktop);
    free(win->picture);
    free(win->mosaic);
    if (win->rich_edit) FreeLibrary(win->rich_edit);
    if (win->token) GdiplusShutdown(win->token);
    free(win);
}
static void finish(WinShot *win, int restore) {
    HWND target=win->previous, hwnd=win->hwnd;
    int focused=GetForegroundWindow()==hwnd;
    SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
    if (win->first) UnregisterHotKey(hwnd,2);
    KillTimer(hwnd,1);
    DestroyWindow(hwnd);
    current=NULL;
    dispose(win);
    if (restore && focused && IsWindowVisible(target)) SetForegroundWindow(target);
}
static void act(WinShot *win, ShotAction action);
static LRESULT CALLBACK text_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinShot *win=(WinShot *)GetWindowLongPtrW(hwnd,GWLP_USERDATA);
    // Transparent Rich Edit owns the caret, selection and IME. Restore only
    // its rectangle from the composited preview, including the ink below it.
    if ((msg==WM_ERASEBKGND || msg==WM_PRINTCLIENT) && wp && win->buffer) {
        POINT origin={0};
        RECT r;
        MapWindowPoints(hwnd,win->hwnd,&origin,1);
        GetClientRect(hwnd,&r);
        BitBlt((HDC)wp,0,0,r.right,r.bottom,win->dc,origin.x,origin.y,SRCCOPY);
        if (msg==WM_ERASEBKGND) return 1;
        int saved=SaveDC((HDC)wp);
        LRESULT result=CallWindowProcW(win->edit_proc,hwnd,msg,wp,PRF_CLIENT);
        if (saved) RestoreDC((HDC)wp,saved);
        return result;
    }
    if (msg==WM_IME_STARTCOMPOSITION) win->composing=1;
    if (msg==WM_IME_ENDCOMPOSITION) win->composing=0;
    if (!win->composing && msg==WM_KEYDOWN) {
        int ctrl=GetKeyState(VK_CONTROL)<0;
        if (ctrl && wp=='A') return SendMessageW(hwnd,EM_SETSEL,0,-1);
        if (wp==VK_ESCAPE || (wp==VK_RETURN && GetKeyState(VK_SHIFT)>=0) || (ctrl && wp=='S')) {
            if (!(lp & (1L<<30))) act(win,shot_key(&win->ui,(int)wp,ctrl));
            return 0;
        }
    }
    if (msg==WM_CHAR && !win->composing && (wp==1 || wp==19 || wp==27 ||
        (wp=='\r' && GetKeyState(VK_SHIFT)>=0))) return 0;
    return CallWindowProcW(win->edit_proc,hwnd,msg,wp,lp);
}
static void size_editor(WinShot *win) {
    Shot *s=&win->ui;
    wchar_t text[SH_TEXT_LIMIT+2];
    int n=GetWindowTextW(win->edit,text,SH_TEXT_LIMIT+2);
    HGDIOBJ old=SelectObject(win->dc,win->edit_font);
    RECT bounds={0};
    TEXTMETRICW tm={0};
    GetTextMetricsW(win->dc,&tm);
    DrawTextW(win->dc,text,n,&bounds,DT_NOPREFIX|DT_CALCRECT|DT_EXPANDTABS);
    SelectObject(win->dc,old);
    int lines=(int)SendMessageW(win->edit,EM_GETLINECOUNT,0,0);
    ShotRect r=sh_edit_box(s,bounds.right,lines*tm.tmHeight);
    int pad=(int)roundf(5*s->dpi);
    SetWindowPos(win->edit,NULL,roundf(r.x),roundf(r.y),ceilf(r.w),ceilf(r.h),SWP_NOZORDER|SWP_NOACTIVATE);
    RECT content={0};
    GetClientRect(win->edit,&content);
    InflateRect(&content,-pad,-pad);
    SendMessageW(win->edit,EM_SETRECTNP,0,(LPARAM)&content);
    SendMessageW(win->edit,EM_SCROLLCARET,0,0);
    InvalidateRect(win->edit,NULL,TRUE);
}
static void edit_text(WinShot *win) {
    Shot *s=&win->ui;
    HFONT font=CreateFontW(-(int)sh_font(s),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,
                           0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
    if (!win->rich_edit) win->rich_edit=LoadLibraryExW(L"Msftedit.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (font && win->rich_edit && !win->edit) {
        // Classic EDIT can erase the preview even with a hollow background
        // brush. Rich Edit supports a transparent client area in plain text mode.
        win->edit=CreateWindowExW(WS_EX_TRANSPARENT,MSFTEDIT_CLASS,L"",WS_CHILD|ES_MULTILINE|ES_WANTRETURN|
            ES_AUTOHSCROLL|ES_AUTOVSCROLL,0,0,1,1,win->hwnd,NULL,GetModuleHandleW(NULL),NULL);
        if (win->edit) {
            SetWindowLongPtrW(win->edit,GWLP_USERDATA,(LONG_PTR)win);
            win->edit_proc=(WNDPROC)SetWindowLongPtrW(win->edit,GWLP_WNDPROC,(LONG_PTR)text_proc);
            SendMessageW(win->edit,EM_SETTEXTMODE,TM_PLAINTEXT,0);
            SendMessageW(win->edit,EM_SETEVENTMASK,0,ENM_CHANGE);
            // Keep an extra unit so a truncated paste cannot silently be accepted.
            SendMessageW(win->edit,EM_SETLIMITTEXT,SH_TEXT_LIMIT+1,0);
        }
    }
    if (!win->edit || !font) {
        if (font) DeleteObject(font);
        s->editing=win->edit!=NULL;
        s->notice="无法打开文字编辑器，请重试";
        return;
    }
    SendMessageW(win->edit,WM_SETFONT,(WPARAM)font,FALSE);
    if (win->edit_font) DeleteObject(win->edit_font);
    win->edit_font=font;
    unsigned rgb=sh_color(s);
    CHARFORMAT2W format={.cbSize=sizeof format,.dwMask=CFM_COLOR,.crTextColor=RGB(rgb>>16,rgb>>8,rgb)};
    SendMessageW(win->edit,EM_SETCHARFORMAT,SCF_ALL,(LPARAM)&format);
    size_editor(win);
    ShowWindow(win->edit,SW_SHOW);
    SetFocus(win->edit);
}
static int finish_text(WinShot *win, ShotAction action) {
    Shot *s=&win->ui;
    if (action!=SH_DISCARD && win->composing) return sh_text_error(s,"请先完成输入法选词");
    wchar_t text[SH_TEXT_LIMIT+2];
    int n=action==SH_DISCARD ? 0 : GetWindowTextW(win->edit,text,SH_TEXT_LIMIT+2);
    ShotRect bounds={0};
    if (n>SH_TEXT_LIMIT) return sh_text_error(s,"文字过长，请缩短后再确认");
    if (n) {
        GpGraphics *g=NULL;
        GpFont *font=text_font(sh_font(s));
        int ok=font && !GdipCreateFromHDC(win->dc,&g);
        if (ok) {
            ShotRect origin={0};
            GdipSetTextRenderingHint(g,4);
            ok=!GdipMeasureString(g,text,n,font,&origin,NULL,&bounds,NULL,NULL);
            GdipDeleteGraphics(g);
        }
        if (font) GdipDeleteFont(font);
        if (!ok) return sh_text_error(s,"无法绘制文字，请重试");
    }
    if (!sh_commit_text(s,text,n,ceilf(bounds.w),ceilf(bounds.h))) return 0;
    SetFocus(win->hwnd);
    DestroyWindow(win->edit);
    win->edit=NULL;
    win->composing=0;
    DeleteObject(win->edit_font);
    win->edit_font=NULL;
    return 1;
}
static void act(WinShot *win, ShotAction action) {
    Shot *s=&win->ui;
    if (action==SH_CANCEL) { finish(win,1); return; }
    if (action==SH_EDIT) edit_text(win);
    if (s->editing && sh_end_edit(action) && !finish_text(win,action)) {
        SetFocus(win->edit);
        InvalidateRect(win->hwnd,NULL,FALSE);
        return;
    }
    if (action==SH_BACK) { free(win->picture); win->picture=NULL; }
    if (action==SH_OPEN_WINDOW) request_window(win);
    if (action==SH_PIN || action==SH_COPY || action==SH_SAVE) {
        free(win->mosaic);
        win->mosaic=NULL;
    }
    if (action==SH_PIN) {
        uint8_t *pixels=render_pixels(s,win->picture ? win->picture : win->screen);
        if (pixels && pin_shot(win,pixels)) { finish(win,1); return; }
        free(pixels);
        s->notice="钉住失败，请重试或保存文件";
    }
    if (action==SH_COPY || action==SH_SAVE) {
        wchar_t path[32768]=L"截图.png";
        if (action==SH_SAVE) {
            OPENFILENAMEW ofn={0};
            ofn.lStructSize=sizeof ofn;
            ofn.hwndOwner=win->hwnd;
            ofn.lpstrFile=path;
            ofn.nMaxFile=32768;
            ofn.lpstrDefExt=L"png";
            ofn.lpstrFilter=L"PNG (*.png)\0*.png\0";
            ofn.Flags=OFN_NOCHANGEDIR|OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_EXPLORER;
            win->saving=1;
            BOOL save=GetSaveFileNameW(&ofn);
            win->saving=0;
            if (!save) { InvalidateRect(win->hwnd,NULL,FALSE); return; }
        }
        size_t length=0;
        int w=s->crop.w,h=s->crop.h;
        uint8_t *pixels=render_pixels(s,win->picture ? win->picture : win->screen);
        uint8_t *png=pixels ? win_shot_encode(pixels,w,h,&length) : NULL;
        int ok=png && (action==SH_COPY ? win_publish_image(png,length,pixels,w,h) : save_png(path,png,length));
        free(png); free(pixels);
        if (ok) { finish(win,1); return; }
        s->notice=action==SH_SAVE?"保存失败，请重新选择位置":"复制失败，请重试或保存文件";
    }
    InvalidateRect(win->hwnd,NULL,FALSE);
}

static LPCWSTR cursor_for(const Shot *s) {
    if (s->drag==SH_MOVE) return IDC_SIZEALL;
    if (s->drag==SH_INK && s->tool==SH_RECT) return IDC_CROSS;
    if (sh_button(s,s->mouse) || sh_full_hit(s,s->mouse)) return IDC_HAND;
    switch (sh_edges(s,s->mouse)) {
        case 1: case 2: return IDC_SIZEWE;
        case 4: case 8: return IDC_SIZENS;
        case 5: case 10: return IDC_SIZENWSE;
        case 6: case 9: return IDC_SIZENESW;
    }
    if (sh_move_cursor(s)) return IDC_SIZEALL;
    if (s->tool==SH_TEXT && sh_in(sh_display(s),s->mouse)) return IDC_IBEAM;
    return IDC_CROSS;
}
static void reveal_shot(WinShot *win) {
    POINT mouse;
    if (GetCursorPos(&mouse))
        shot_move(&win->ui,(ShotPoint){mouse.x-win->monitor.left,mouse.y-win->monitor.top});
    HWND hwnd=win->hwnd;
    ShowWindow(hwnd,SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    UpdateWindow(hwnd);
}

static int capture_failed;
static void take_desktop(WinShot *win) {
    WindowFrame *job=win->first;
    if (!job || !InterlockedCompareExchange(&job->done,0,0)) return;
    KillTimer(win->hwnd,2);
    UnregisterHotKey(win->hwnd,2);
    if (!job->pixels) { capture_failed=1; finish(win,0); return; }
    win->desktop=job->desktop;
    win->screen=job->pixels;
    job->desktop=NULL; job->pixels=NULL;
    win->first=NULL;
    release_frame(job);
    EnumWindows(enum_target,(LPARAM)win);
    reveal_shot(win);
}

static LRESULT CALLBACK shot_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinShot *win=(WinShot *)GetWindowLongPtrW(hwnd,GWLP_USERDATA);
    if (!win) return DefWindowProcW(hwnd,msg,wp,lp);
    Shot *s=&win->ui;
    ShotPoint p={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    switch (msg) {
        case WM_COMMAND:
            if (win->edit && (HWND)lp==win->edit && HIWORD(wp)==EN_CHANGE) {
                if (s->notice) { s->notice=NULL; InvalidateRect(hwnd,NULL,FALSE); }
                size_editor(win);
                return 0;
            }
            break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            // Preserve the union of all pending moves before BeginPaint
            // validates it. The bounding rectangle can span the whole screen.
            HRGN dirty=CreateRectRgn(0,0,0,0);
            RECT bounds;
            if (dirty && (GetUpdateRgn(hwnd,dirty,FALSE)==ERROR ||
                (GetRgnBox(dirty,&bounds)==SIMPLEREGION && bounds.left==0 && bounds.top==0 &&
                 bounds.right==s->width && bounds.bottom==s->height))) {
                DeleteObject(dirty);
                dirty=NULL;
            }
            HDC dc=BeginPaint(hwnd,&ps);
            if (!win->first) paint(win,dc,dirty);
            if (dirty) DeleteObject(dirty);
            EndPaint(hwnd,&ps);
            if (win->edit) InvalidateRect(win->edit,NULL,TRUE);
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(wp)==WA_INACTIVE) s->space=0;
            if (LOWORD(wp)==WA_INACTIVE && !win->saving) PostMessageW(hwnd,WM_APP+1,0,0);
            break;
        case WM_APP+1:
            if (!win->saving && GetForegroundWindow()!=hwnd) finish(win,0);
            return 0;
        case WM_CLOSE: case WM_DISPLAYCHANGE: case WM_DPICHANGED:
            if (!win->saving) finish(win,0);
            return 0;
        case WM_HOTKEY:
            if (wp==2 && win->first) finish(win,0);
            return 0;
        case WM_APP+2: take_desktop(win); return 0;
        case WM_TIMER:
            if (wp==2) take_desktop(win);
            else take_window(win);
            return 0;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(NULL,win->pending?IDC_WAIT:cursor_for(s)));
            return TRUE;
        case WM_MOUSEMOVE:
            if (!win->pending) {
                move_pointer(win,p);
                SetCursor(LoadCursorW(NULL,cursor_for(s)));
            }
            return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
            if (!win->pending) {
                ShotAction a=shot_down(s,p,msg==WM_LBUTTONDBLCLK);
                if (s->drag!=SH_IDLE) SetCapture(hwnd);
                act(win,a);
            }
            return 0;
        case WM_LBUTTONUP:
            if (!win->pending) {
                ShotAction a=shot_up(s,p);
                if (GetCapture()==hwnd) ReleaseCapture();
                act(win,a);
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (s->drag!=SH_IDLE) act(win,shot_key(s,27,0));
            return 0;
        case WM_KEYUP:
            if (wp!=VK_SPACE || !s->space) break;
            s->space=0;
            if (s->tool && s->tool!=SH_RECT) InvalidateRect(hwnd,NULL,FALSE);
            if (!win->pending) SetCursor(LoadCursorW(NULL,cursor_for(s)));
            return 0;
        case WM_RBUTTONDOWN: case WM_KEYDOWN:
            if (msg==WM_KEYDOWN && (lp & (1L<<30))) return 0;
            if (msg==WM_RBUTTONDOWN) wp=VK_ESCAPE;
            else if (wp==VK_SPACE && !win->pending && !s->editing && s->source==SH_DESKTOP) {
                s->space=1;
                if (s->tool && s->tool!=SH_RECT) InvalidateRect(hwnd,NULL,FALSE);
                SetCursor(LoadCursorW(NULL,cursor_for(s)));
                return 0;
            }
            if (win->pending) {
                if (wp==VK_ESCAPE) finish(win,1);
            } else {
                ShotAction a=shot_key(s,(int)wp,GetKeyState(VK_CONTROL)<0);
                if (s->drag==SH_IDLE && GetCapture()==hwnd) ReleaseCapture();
                act(win,a);
            }
            return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

uint32_t ct_shot_active(void) {
    if (capture_failed) { capture_failed=0; return 2; }
    return current!=NULL;
}
uint32_t ct_shot_begin(const uint8_t *bytes, uint64_t length) {
    if (current) return 1;
    capture_failed=0;
    MONITORINFO mi={0};
    mi.cbSize=sizeof mi;
    POINT mouse;
    if (!GetCursorPos(&mouse) ||
        !GetMonitorInfoW(MonitorFromPoint(mouse,MONITOR_DEFAULTTONEAREST),&mi)) return 0;
    int w=mi.rcMonitor.right-mi.rcMonitor.left,h=mi.rcMonitor.bottom-mi.rcMonitor.top;
    if (!shot_valid(w,h)) return 0;
    WNDCLASSW wc={0};
    wc.style=CS_DBLCLKS;
    wc.lpfnWndProc=shot_proc;
    wc.hInstance=GetModuleHandleW(NULL);
    wc.lpszClassName=L"CliptoolsScreenshot";
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return 0;
    WinShot *win=calloc(1,sizeof(*win));
    if (!win) return 0;
    win->monitor=mi.rcMonitor;
    win->previous=GetForegroundWindow();
    GpStart start={1,NULL,FALSE,FALSE};
    if (GdiplusStartup(&win->token,&start,NULL)) { free(win); return 0; }
    win->hwnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,wc.lpszClassName,L"截图与标注",WS_POPUP|WS_CLIPCHILDREN,
        mi.rcMonitor.left,mi.rcMonitor.top,w,h,NULL,NULL,wc.hInstance,NULL);
    if (!win->hwnd) goto fail;
    shot_init(&win->ui,w,h,GetDpiForWindow(win->hwnd)/96.f);
    uint8_t *unused=NULL;
    win->buffer=bitmap(w,h,&unused);
    win->dc=CreateCompatibleDC(NULL);
    if (!win->buffer || !win->dc || !(win->old=SelectObject(win->dc,win->buffer))) goto fail;
    if (length) {
        int iw=0,ih=0;
        win->picture=win_shot_decode(bytes,length,&iw,&ih);
        if (!win->picture || !shot_valid(iw,ih)) goto fail;
        shot_source(&win->ui,SH_HISTORY,iw,ih);
    } else {
        WindowFrame *job=calloc(1,sizeof(*job));
        if (!job) goto fail;
        win->first=job;
        job->refs=1;
        job->monitor=mi.rcMonitor;
        job->width=w; job->height=h;
        job->window=win->hwnd;
        if (!SetTimer(win->hwnd,2,50,NULL)) goto fail;
        // Keep the overlay hidden until capture completes. Own Esc only
        // during this interval, without installing a keyboard hook.
        RegisterHotKey(win->hwnd,2,MOD_NOREPEAT,VK_ESCAPE);
        InterlockedIncrement(&job->refs);
        HANDLE thread=CreateThread(NULL,0,freeze,job,0,NULL);
        if (!thread) { release_frame(job); UnregisterHotKey(win->hwnd,2); goto fail; }
        CloseHandle(thread);
    }
    current=win;
    SetWindowLongPtrW(win->hwnd,GWLP_USERDATA,(LONG_PTR)win);
    if (!win->first) reveal_shot(win);
    return 1;
fail:
    if (win->hwnd) DestroyWindow(win->hwnd);
    dispose(win);
    return 0;
}
