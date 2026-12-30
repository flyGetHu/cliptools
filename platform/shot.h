// Short-lived native overlay. Coordinates in this file are always physical
// pixels. Only the preview transform changes when a source is fitted to a screen.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { float x, y; } ShotPoint;
typedef struct { float x, y, w, h; } ShotRect;
typedef enum { SH_STAY, SH_OPEN_WINDOW, SH_BACK, SH_COPY, SH_SAVE, SH_PIN, SH_CANCEL,
               SH_EDIT, SH_CONFIRM, SH_DISCARD } ShotAction;
typedef enum { SH_DESKTOP, SH_WINDOW, SH_HISTORY } ShotSource;
typedef enum { SH_NONE, SH_ARROW, SH_RECT, SH_PEN, SH_TEXT, SH_MOSAIC, SH_COLOR, SH_WIDTH,
               SH_UNDO, SH_DISK, SH_TACK, SH_EXIT, SH_DONE } ShotButton;
typedef enum { SH_IDLE, SH_SELECT, SH_MOVE, SH_RESIZE, SH_INK, SH_PRESS, SH_FULL_PRESS } ShotDrag;
enum { SH_TEXT_LIMIT=1024, SH_TEXT_CAPACITY=16384 };
typedef struct {
    ShotButton tool;
    unsigned first, count, rgb;
    float width;
    unsigned offset;               // UTF-16 offset for text, count is its length
    int brush;                     // freehand mosaic instead of a rectangle
} ShotMark;
typedef struct {
    ShotRect box;
    uintptr_t id;
} ShotTarget;

typedef struct {
    int width, height;             // display, local to the monitor under the pointer
    float dpi;
    int iw, ih;                    // current source
    float zoom, ox, oy;
    ShotSource source;
    ShotTarget windows[256];       // front to back, never persist titles or handles
    unsigned window_count;
    uintptr_t candidate;
    ShotRect crop, initial;
    ShotPoint mouse, anchor;
    ShotButton tool, pressed;
    ShotDrag drag;
    int selected, edges, space, hidden, color, weight;
    int editing, font, discard_pending;
    int mosaic_size, mosaic_brush;
    unsigned mosaic_revision;      // invalidates the flattened preview through the last mosaic
    const char *notice;
    unsigned count, used, chars;
    ShotMark marks[512];
    ShotPoint points[65536];
    uint16_t text[SH_TEXT_CAPACITY];
} Shot;

static inline int shot_valid(int w, int h) {
    return w > 0 && h > 0 && w <= 32768 && h <= 32768 && (uint64_t)w*h <= 64u*1024*1024;
}
// Validate the exact pixel rectangle before either platform allocates
// a surface or converts coordinates to integers.
static inline int shot_crop_valid(const Shot *s) {
    ShotRect r=s->crop;
    return s->selected && shot_valid(s->iw,s->ih) &&
        r.x>=0 && r.y>=0 && r.w>=1 && r.h>=1 &&
        r.x+r.w<=s->iw && r.y+r.h<=s->ih &&
        r.x==floorf(r.x) && r.y==floorf(r.y) && r.w==floorf(r.w) && r.h==floorf(r.h);
}
static inline float sh_clamp(float f, float lo, float hi) {
    return fmaxf(lo, fminf(hi, f));
}
static inline int sh_in(ShotRect r, ShotPoint p) {
    return p.x >= r.x && p.y >= r.y && p.x < r.x+r.w && p.y < r.y+r.h;
}
static inline ShotRect sh_span(ShotPoint a, ShotPoint b) {
    return (ShotRect){fminf(a.x,b.x),fminf(a.y,b.y),fabsf(a.x-b.x),fabsf(a.y-b.y)};
}
static inline ShotPoint sh_point(const Shot *s, ShotPoint p) {
    return (ShotPoint){sh_clamp((p.x-s->ox)/s->zoom,0,s->iw),
                       sh_clamp((p.y-s->oy)/s->zoom,0,s->ih)};
}
static inline ShotRect sh_display(const Shot *s) {
    ShotRect r = s->crop;
    return (ShotRect){s->ox+r.x*s->zoom,s->oy+r.y*s->zoom,r.w*s->zoom,r.h*s->zoom};
}
static inline unsigned sh_color(const Shot *s) {
    static const unsigned colors[] = {0xff4048,0xffac15,0x17bd79,0x247aff,0xffffff,0x151a25};
    return colors[s->color];
}
static inline float sh_width(const Shot *s) {
    return (1.5f + 1.5f*s->weight)*s->dpi;
}
static inline float sh_font(const Shot *s) {
    static const float sizes[]={14,20,28};
    return roundf(sizes[s->font]*s->dpi);
}
static inline int sh_mosaic_step(const Shot *s) {
    static const int size[]={8,14,24};
    return (int)roundf(size[s->mosaic_size]*s->dpi/s->zoom);
}
static inline int sh_same_tile(ShotPoint a, ShotPoint b, int step) {
    return (int)a.x/step==(int)b.x/step && (int)a.y/step==(int)b.y/step;
}
static inline unsigned sh_mosaic_end(const Shot *s) {
    unsigned end=s->count;
    while (end && s->marks[end-1].tool!=SH_MOSAIC) --end;
    return end;
}
static inline void shot_source(Shot *s, ShotSource source, int w, int h) {
    ++s->mosaic_revision;
    s->source = source;
    s->iw = w; s->ih = h;
    s->selected = source != SH_DESKTOP;
    s->crop = s->selected ? (ShotRect){0,0,w,h} : (ShotRect){0};
    s->zoom = 1;
    if (s->selected) {
        // Leave space below the image for the toolbar. Do not upscale small images.
        float margin = fminf(68*s->dpi,s->height*.16f);
        s->zoom = fminf(1,fminf((s->width-0.5f*margin)/w,(s->height-2*margin)/h));
    }
    s->ox = (s->width-w*s->zoom)*.5f;
    s->oy = (s->height-h*s->zoom)*.5f;
    s->candidate = 0; s->count = s->used = s->chars = 0; s->editing=0;
    s->drag = SH_IDLE; s->space = 0;
    s->tool = source == SH_WINDOW ? SH_RECT : SH_NONE; s->hidden = 0; s->notice = NULL;
    s->discard_pending=0;
}
static inline void shot_init(Shot *s, int w, int h, float dpi) {
    s->width = w; s->height = h;
    s->dpi = sh_clamp(dpi,1,4);
    s->weight = s->font = s->mosaic_size = 1;
    s->mosaic_brush=0;
    shot_source(s,SH_DESKTOP,w,h);
}
static inline void shot_target(Shot *s, uintptr_t id, ShotRect r) {
    if (!id || s->window_count >= 256 || r.w < 8 || r.h < 8) return;
    float x = fmaxf(0,r.x), y = fmaxf(0,r.y);
    r.w = fminf(s->width,r.x+r.w)-x;
    r.h = fminf(s->height,r.y+r.h)-y;
    r.x = x; r.y = y;
    if (r.w > 0 && r.h > 0) s->windows[s->window_count++] = (ShotTarget){r,id};
}
static inline void sh_hover(Shot *s) {
    s->candidate = 0;
    s->crop = (ShotRect){0,0,s->width,s->height};
    for (unsigned i=0; i<s->window_count; ++i) {
        if (sh_in(s->windows[i].box,s->mouse)) {
            s->crop = s->windows[i].box;
            s->candidate = s->windows[i].id;
            break;
        }
    }
}
static inline float sh_unit(const Shot *s) { return fminf(s->dpi, s->width/(32.f+36*SH_DONE)); }
static inline ShotRect sh_full_button(const Shot *s) {
    float u=sh_unit(s);
    return (ShotRect){s->width*.5f+96*u,18*u,76*u,33*u};
}
static inline int sh_full_visible(const Shot *s) {
    return s->source==SH_DESKTOP && !s->selected && !s->notice &&
           (s->drag==SH_IDLE || s->drag==SH_FULL_PRESS);
}
static inline int sh_full_hit(const Shot *s, ShotPoint p) {
    return sh_full_visible(s) && sh_in(sh_full_button(s),p);
}
static inline ShotRect sh_bar(const Shot *s) {
    ShotRect r = sh_display(s);
    float u = sh_unit(s), w = (8+36*SH_DONE)*u, h = 44*u, gap = 10*u;
    float x = sh_clamp(r.x+r.w-w,gap,s->width-w-gap);
    float y = r.y+r.h+gap;
    if (y+h+4*u > s->height) y = r.y-h-gap;
    if (y < 4*u) y = s->editing && s->anchor.y*s->zoom+s->oy>s->height/2 ? gap:s->height-h-gap;
    return (ShotRect){x,y,w,h};
}
static inline int sh_show_bar(const Shot *s) {
    return s->selected && !s->hidden && (s->drag == SH_IDLE || s->drag == SH_PRESS);
}
static inline ShotButton sh_button(const Shot *s, ShotPoint p) {
    if (!sh_show_bar(s) || !sh_in(sh_bar(s),p)) return SH_NONE;
    float x = (p.x-sh_bar(s).x)/sh_unit(s);
    return (ShotButton)(1+(int)sh_clamp(floorf((x-4)/36),0,SH_DONE-1));
}

// Native controls own selection, marked text and typing undo. Only confirmed
// plain text enters the same source-pixel mark stack as the drawing tools.
static inline ShotPoint sh_text_origin(const Shot *s, float w, float h) {
    ShotRect r=sh_display(s);
    return (ShotPoint){sh_clamp(s->ox+s->anchor.x*s->zoom,r.x,r.x+r.w-w),
                       sh_clamp(s->oy+s->anchor.y*s->zoom,r.y,r.y+r.h-h)};
}
static inline ShotRect sh_edit_box(const Shot *s, float w, float h) {
    float pad=5*s->dpi;
    // Reserve a line even before the first character. Let long drafts scroll
    // inside the control so the toolbar and error hint remain accessible.
    h=fmaxf(1.4f*sh_font(s),fminf(h,fminf(sh_display(s).h,s->height-136*s->dpi)));
    ShotPoint p=sh_text_origin(s,w,h);
    w=fminf(s->width,fmaxf(w+4*pad,96*s->dpi));
    h=fminf(s->height,h+2*pad);
    return (ShotRect){sh_clamp(p.x-pad,0,s->width-w),sh_clamp(p.y-pad,0,s->height-h),w,h};
}
static inline int sh_end_edit(ShotAction a) {
    return a==SH_CONFIRM || a==SH_DISCARD || a==SH_PIN || a==SH_SAVE || a==SH_COPY;
}
static inline int sh_text_error(Shot *s, const char *notice) {
    s->tool=SH_TEXT;
    s->notice=notice;
    return 0;
}
static inline int sh_commit_text(Shot *s, const uint16_t *text, size_t n, float w, float h) {
    if (!s->editing) return 0;
    if (n>SH_TEXT_LIMIT) return sh_text_error(s,"文字过长，请缩短后再确认");
    unsigned length=0;
    int visible=0;
    for (size_t i=0;i<n;++i) {
        uint16_t ch=text[i];
        if (ch=='\r') {
            if (i+1<n && text[i+1]=='\n') ++i;
            ch='\n';
        }
        if (ch=='\t') ch=' ';
        if (ch<' ' && ch!='\n') continue;
        if (ch>' ' && ch!=0x3000 && ch!=0xa0) visible=1;
        if (s->chars+length>=SH_TEXT_CAPACITY)
            return sh_text_error(s,"文字已达上限，请缩短或撤销");
        s->text[s->chars+length++]=ch;
    }
    if (visible) {
        ShotRect r=sh_display(s);
        if (!(w>0 && h>0 && w<=r.w && h<=r.h))
            return sh_text_error(s,"文字超出选区，请换行、缩小字号或精简");
        ShotPoint p=sh_text_origin(s,w,h);
        s->marks[s->count++]=(ShotMark){SH_TEXT,s->used,length,sh_color(s),sh_font(s)/s->zoom,s->chars,0};
        s->points[s->used++]=sh_point(s,p);
        s->chars+=length;
    }
    s->editing=0;
    s->notice=NULL;
    return 1;
}

// Only a desktop crop can be repositioned. The move gesture is latched
// on mouse down, so releasing Space mid-drag cannot start a mark.
static inline int sh_crop_controls(const Shot *s) {
    return s->selected && s->source==SH_DESKTOP && !s->editing &&
           (!s->tool || s->tool==SH_RECT || s->space);
}
static inline int sh_move_cursor(const Shot *s) {
    return s->drag==SH_MOVE || (s->drag==SH_IDLE && sh_crop_controls(s) &&
           (!s->tool || s->space) && sh_in(sh_display(s),s->mouse));
}
static inline int sh_edges(const Shot *s, ShotPoint p) {
    if (!sh_crop_controls(s)) return 0;
    ShotRect r = sh_display(s);
    float hit = 6*s->dpi;
    if (!sh_in((ShotRect){r.x-hit,r.y-hit,r.w+2*hit,r.h+2*hit},p)) return 0;
    float l=fabsf(p.x-r.x), t=fabsf(p.y-r.y), b=fabsf(p.y-r.y-r.h), right=fabsf(p.x-r.x-r.w);
    return (fminf(l,right)<hit ? (l<right ? 1:2) : 0) |
           (fminf(t,b)<hit ? (t<b ? 4:8) : 0);
}
static inline void sh_undo(Shot *s) {
    if (!s->count) return;
    const ShotMark *m=&s->marks[--s->count];
    s->used=m->first;
    if (m->tool==SH_TEXT) s->chars=m->offset;
    if (m->tool==SH_MOSAIC) ++s->mosaic_revision;
}
static inline ShotAction sh_action(Shot *s, ShotButton b) {
    if (!s->selected) return SH_STAY;
    s->notice = NULL;
    if (b>=SH_ARROW && b<=SH_MOSAIC) {
        s->tool = s->tool == b ? SH_NONE : b;
        return s->editing ? SH_CONFIRM : SH_STAY;
    }
    if (b==SH_COLOR) {
        if (s->tool==SH_MOSAIC) s->mosaic_brush=!s->mosaic_brush;
        else s->color = (s->color+1)%6;
    }
    if (b==SH_WIDTH) {
        if (s->tool==SH_TEXT) s->font=(s->font+1)%3;
        else if (s->tool==SH_MOSAIC) s->mosaic_size=(s->mosaic_size+1)%3;
        else s->weight = (s->weight+1)%3;
    }
    if (s->editing && (b==SH_COLOR || b==SH_WIDTH)) return SH_EDIT;
    if (s->editing && b==SH_UNDO) return SH_DISCARD;
    if (b==SH_UNDO) sh_undo(s);
    if (b==SH_DISK) return SH_SAVE;
    if (b==SH_TACK) return SH_PIN;
    if (b==SH_EXIT) return SH_CANCEL;
    if (b==SH_DONE) return SH_COPY;
    return SH_STAY;
}
// Escape and right click unwind the current gesture before leaving the image.
// A second consecutive cancel confirms losing completed marks. Hover is safe.
static inline ShotAction sh_cancel(Shot *s) {
    if (s->drag!=SH_IDLE) {
        if (s->drag==SH_INK) sh_undo(s);
        if (s->drag==SH_SELECT || s->drag==SH_MOVE || s->drag==SH_RESIZE) {
            s->crop=s->initial;
            ++s->mosaic_revision;
        }
        s->drag=SH_IDLE;
        return SH_STAY;
    }
    if (s->editing) return SH_DISCARD;
    // An untouched default rectangle must not add an extra Escape.
    int default_rect=s->tool==SH_RECT && s->source!=SH_HISTORY;
    if (!s->discard_pending && ((s->tool && !default_rect) || s->count)) {
        s->tool=SH_NONE;
        s->discard_pending=s->count!=0;
        s->notice=s->discard_pending ? "再按 Esc 或右键放弃标注" : NULL;
        return SH_STAY;
    }
    if (s->source==SH_HISTORY || !s->selected) return SH_CANCEL;
    shot_source(s,SH_DESKTOP,s->width,s->height);
    sh_hover(s);
    return SH_BACK;
}
static inline ShotAction shot_key(Shot *s, int key, int primary) {
    if (key==27) return sh_cancel(s);
    if (s->discard_pending) {
        s->discard_pending=0;
        s->notice=NULL;
    }
    if (s->editing && s->drag==SH_IDLE) {
        if (key==13) return SH_CONFIRM;
        if (primary && key=='S') return SH_SAVE;
        return SH_STAY;
    }
    if (s->drag != SH_IDLE) return SH_STAY;
    // An established crop is a privacy boundary, including before the first mark.
    if (!primary && key=='F' && s->source==SH_DESKTOP && !s->selected) {
        s->crop=(ShotRect){0,0,s->width,s->height};
        s->selected=1; s->tool=SH_RECT; s->hidden=0; s->candidate=0; s->notice=NULL;
    }
    if (!s->selected) return SH_STAY;
    if (key==13 || (primary && key=='C')) return SH_COPY;
    if (primary && key=='Z') return sh_action(s,SH_UNDO);
    if (primary && key=='S') return SH_SAVE;
    if (!primary && key=='B') return SH_PIN;
    if (!primary && key=='A') return sh_action(s,SH_ARROW);
    if (!primary && key=='R') return sh_action(s,SH_RECT);
    if (!primary && key=='P') return sh_action(s,SH_PEN);
    if (!primary && key=='T') return sh_action(s,SH_TEXT);
    if (!primary && key=='M') return sh_action(s,SH_MOSAIC);
    if (key==9) s->hidden=!s->hidden;
    return SH_STAY;
}
static inline ShotAction shot_down(Shot *s, ShotPoint p, int twice) {
    if (s->drag!=SH_IDLE) return SH_STAY;
    s->mouse=p;
    if (sh_full_hit(s,p)) { s->drag=SH_FULL_PRESS; return SH_STAY; }
    // The second click of a double click on Full Screen must not copy the screen.
    if (twice && s->source==SH_DESKTOP && s->selected && s->crop.w==s->width &&
        s->crop.h==s->height && sh_in(sh_full_button(s),p)) return SH_STAY;
    s->discard_pending=0;
    s->notice=NULL;
    s->pressed=sh_button(s,p);
    if (s->pressed) { s->drag=SH_PRESS; return SH_STAY; }
    if (s->editing) return SH_CONFIRM;
    s->initial=s->crop;
    s->anchor=sh_point(s,p);
    if (!s->selected) {
        sh_hover(s);
        s->drag=SH_SELECT;
        return SH_STAY;
    }
    if (twice && !s->space && sh_in(sh_display(s),p) &&
        (!s->tool || (s->tool==SH_RECT && s->source!=SH_HISTORY))) return SH_COPY;
    s->edges=sh_edges(s,p);
    if (s->edges) s->drag=SH_RESIZE;
    else if (sh_in(sh_display(s),p)) {
        if (s->space && s->source==SH_DESKTOP) s->drag=SH_MOVE;
        else if (s->tool) {
            if (s->count==512 || s->used+(s->tool==SH_TEXT?1:2)>65536) {
                s->notice="标注已达上限，请先撤销"; return SH_STAY;
            }
            if (s->tool==SH_TEXT) {
                s->editing=1;
                return SH_EDIT;
            }
            ShotMark *m=&s->marks[s->count++];
            *m=(ShotMark){s->tool,s->used,2,sh_color(s),sh_width(s)/s->zoom,0,0};
            if (s->tool==SH_MOSAIC) {
                m->width=sh_mosaic_step(s);
                m->brush=s->mosaic_brush;
                ++s->mosaic_revision;
            }
            s->points[s->used++]=s->anchor; s->points[s->used++]=s->anchor;
            s->drag=SH_INK;
        } else if (s->source==SH_DESKTOP) s->drag=SH_MOVE;
    }
    return SH_STAY;
}
// Idle pointer moves generally need a cursor update only. Avoid re-compositing
// a 4K monitor unless the highlighted window, hover or gesture changed.
static inline int shot_move(Shot *s, ShotPoint p) {
    ShotPoint previous=s->mouse;
    s->mouse=p;
    if (s->drag==SH_FULL_PRESS) return sh_full_hit(s,previous)!=sh_full_hit(s,p);
    if (s->drag==SH_IDLE || s->drag==SH_PRESS) {
        if (s->selected) {
            if (sh_button(s,previous)!=sh_button(s,p)) return 1;
            if (s->tool!=SH_MOSAIC || !s->mosaic_brush) return 0;
            ShotRect box=sh_display(s);
            if (sh_in(box,p)!=sh_in(box,previous)) return 1;
            return sh_in(box,p) && !sh_same_tile(sh_point(s,p),sh_point(s,previous),sh_mosaic_step(s));
        }
        uintptr_t before=s->candidate;
        float width=s->crop.w;
        sh_hover(s);
        return before!=s->candidate || !width || sh_full_hit(s,previous)!=sh_full_hit(s,p);
    }
    ShotPoint q=sh_point(s,p);
    ShotRect r=s->initial;
    float dx=roundf(q.x-s->anchor.x), dy=roundf(q.y-s->anchor.y);
    if (s->drag==SH_SELECT) {
        if (s->candidate && fabsf(dx)<3*s->dpi && fabsf(dy)<3*s->dpi) return 0;
        s->candidate=0;
        s->crop=sh_span(s->anchor,q);
    } else if (s->drag==SH_MOVE) {
        ++s->mosaic_revision;
        s->crop.x=sh_clamp(r.x+dx,0,s->iw-r.w);
        s->crop.y=sh_clamp(r.y+dy,0,s->ih-r.h);
    } else if (s->drag==SH_RESIZE) {
        ++s->mosaic_revision;
        float x=r.x,y=r.y,endX=r.x+r.w,endY=r.y+r.h;
        if (s->edges&1) x=sh_clamp(x+dx,0,endX-2);
        if (s->edges&2) endX=sh_clamp(endX+dx,x+2,s->iw);
        if (s->edges&4) y=sh_clamp(y+dy,0,endY-2);
        if (s->edges&8) endY=sh_clamp(endY+dy,y+2,s->ih);
        s->crop=(ShotRect){x,y,endX-x,endY-y};
    } else if (s->drag==SH_INK) {
        ShotMark *m=&s->marks[s->count-1];
        q.x=sh_clamp(q.x,s->crop.x,s->crop.x+s->crop.w);
        q.y=sh_clamp(q.y,s->crop.y,s->crop.y+s->crop.h);
        if (m->tool==SH_PEN || m->brush) {
            ShotPoint last=s->points[s->used-1];
            if (m->brush ? sh_same_tile(q,last,(int)m->width) :
                           hypotf(q.x-last.x,q.y-last.y)*s->zoom < .7f*s->dpi) return 0;
            if (s->used==65536) { s->notice="画笔已达上限，请先撤销"; return 1; }
            ++m->count; ++s->used;
        }
        s->points[s->used-1]=q;
        if (m->tool==SH_MOSAIC) ++s->mosaic_revision;
    }
    return 1;
}
static inline ShotAction shot_up(Shot *s, ShotPoint p) {
    ShotDrag drag=s->drag;
    if (drag==SH_IDLE) return SH_STAY;
    shot_move(s,p);
    s->drag=SH_IDLE;
    if (drag==SH_FULL_PRESS) {
        if (sh_full_hit(s,p)) return shot_key(s,'F',0);
        sh_hover(s);
        return SH_STAY;
    }
    if (drag==SH_PRESS && sh_button(s,p)==s->pressed) return sh_action(s,s->pressed);
    if (drag==SH_SELECT) {
        if (s->candidate) return SH_OPEN_WINDOW;
        if (s->crop.w<2 || s->crop.h<2) { sh_hover(s); return SH_STAY; }
        s->crop.x=roundf(s->crop.x); s->crop.y=roundf(s->crop.y);
        s->crop.w=roundf(s->crop.w); s->crop.h=roundf(s->crop.h);
        s->selected=1; s->tool=SH_RECT;
    } else if (drag==SH_INK) {
        ShotPoint q=s->points[s->used-1];
        if (s->tool==SH_MOSAIC) {
            ShotRect area=sh_span(s->anchor,q);
            if (!s->mosaic_brush && (area.w<2 || area.h<2)) sh_undo(s);
        } else if (s->tool!=SH_PEN && hypotf(q.x-s->anchor.x,q.y-s->anchor.y)*s->zoom<2*s->dpi) sh_undo(s);
    }
    return SH_STAY;
}

// Scale from the initial preview on every step to avoid cumulative rounding.
// Keep the point under the pointer fixed, in either native coordinate system.
static inline ShotRect sh_pin_frame(ShotRect frame, ShotPoint base, ShotPoint cursor, float scale) {
    float w=fmaxf(1,roundf(base.x*scale)), h=fmaxf(1,roundf(base.y*scale));
    return (ShotRect){roundf(cursor.x+(frame.x-cursor.x)*w/frame.w),
                      roundf(cursor.y+(frame.y-cursor.y)*h/frame.h),w,h};
}
static inline float sh_pin_scale(float scale, int direction) {
    return sh_clamp(scale*(direction>0 ? 1.2f : 1/1.2f),.1f,4);
}
