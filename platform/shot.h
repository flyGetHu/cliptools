// Short-lived native overlay. Coordinates in this file are always physical
// pixels. Only the preview transform changes when a source is fitted to a screen.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { float x, y; } ShotPoint;
typedef struct { float x, y, w, h; } ShotRect;
typedef enum { SH_STAY, SH_OPEN_WINDOW, SH_BACK, SH_COPY, SH_SAVE, SH_CANCEL } ShotAction;
typedef enum { SH_DESKTOP, SH_WINDOW, SH_HISTORY } ShotSource;
typedef enum { SH_NONE, SH_ARROW, SH_RECT, SH_PEN, SH_COLOR, SH_WIDTH,
               SH_UNDO, SH_DISK, SH_EXIT, SH_DONE } ShotButton;
typedef enum { SH_IDLE, SH_SELECT, SH_MOVE, SH_RESIZE, SH_INK, SH_PRESS } ShotDrag;
typedef struct {
    ShotButton tool;
    unsigned first, count, rgb;
    float width;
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
    int selected, edges, hidden, color, weight;
    const char *notice;
    unsigned count, used;
    ShotMark marks[512];
    ShotPoint points[65536];
} Shot;

static inline int shot_valid(int w, int h) {
    return w > 0 && h > 0 && w <= 32768 && h <= 32768 && (uint64_t)w*h <= 64u*1024*1024;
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
static inline void shot_source(Shot *s, ShotSource source, int w, int h) {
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
    s->candidate = 0; s->count = s->used = 0;
    s->drag = SH_IDLE; s->tool = SH_NONE; s->hidden = 0; s->notice = NULL;
}
static inline void shot_init(Shot *s, int w, int h, float dpi) {
    s->width = w; s->height = h;
    s->dpi = sh_clamp(dpi,1,4);
    s->weight = 1;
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
static inline float sh_unit(const Shot *s) { return fminf(s->dpi, s->width/356.f); }
static inline ShotRect sh_bar(const Shot *s) {
    ShotRect r = sh_display(s);
    float u = sh_unit(s), w = 332*u, h = 44*u, gap = 10*u;
    float x = sh_clamp(r.x+r.w-w,gap,s->width-w-gap);
    float y = r.y+r.h+gap;
    if (y+h+4*u > s->height) y = r.y-h-gap;
    if (y < 4*u) y = s->height-h-gap;
    return (ShotRect){x,y,w,h};
}
static inline int sh_show_bar(const Shot *s) {
    return s->selected && !s->hidden && (s->drag == SH_IDLE || s->drag == SH_PRESS);
}
static inline ShotButton sh_button(const Shot *s, ShotPoint p) {
    if (!sh_show_bar(s) || !sh_in(sh_bar(s),p)) return SH_NONE;
    float x = (p.x-sh_bar(s).x)/sh_unit(s);
    return (ShotButton)(1+(int)sh_clamp(floorf((x-4)/36),0,8));
}

static inline int sh_edges(const Shot *s, ShotPoint p) {
    if (!s->selected || s->tool || s->source != SH_DESKTOP) return 0;
    ShotRect r = sh_display(s);
    float hit = 6*s->dpi;
    if (!sh_in((ShotRect){r.x-hit,r.y-hit,r.w+2*hit,r.h+2*hit},p)) return 0;
    float l=fabsf(p.x-r.x), t=fabsf(p.y-r.y), b=fabsf(p.y-r.y-r.h), right=fabsf(p.x-r.x-r.w);
    return (fminf(l,right)<hit ? (l<right ? 1:2) : 0) |
           (fminf(t,b)<hit ? (t<b ? 4:8) : 0);
}
static inline void sh_undo(Shot *s) {
    if (s->count) s->used = s->marks[--s->count].first;
}
static inline ShotAction sh_action(Shot *s, ShotButton b) {
    if (!s->selected) return SH_STAY;
    s->notice = NULL;
    if (b>=SH_ARROW && b<=SH_PEN) s->tool = s->tool == b ? SH_NONE : b;
    if (b==SH_COLOR) s->color = (s->color+1)%6;
    if (b==SH_WIDTH) s->weight = (s->weight+1)%3;
    if (b==SH_UNDO) sh_undo(s);
    if (b==SH_DISK) return SH_SAVE;
    if (b==SH_EXIT) return SH_CANCEL;
    if (b==SH_DONE) return SH_COPY;
    return SH_STAY;
}
static inline ShotAction shot_key(Shot *s, int key, int primary) {
    if (key==27) {
        if (s->drag != SH_IDLE) {
            if (s->drag==SH_INK) sh_undo(s);
            if (s->drag==SH_SELECT || s->drag==SH_MOVE || s->drag==SH_RESIZE) s->crop=s->initial;
            s->drag=SH_IDLE;
        } else if (s->source==SH_HISTORY || !s->selected) return SH_CANCEL;
        else {
            shot_source(s,SH_DESKTOP,s->width,s->height);
            sh_hover(s);
            return SH_BACK;
        }
        return SH_STAY;
    }
    if (s->drag != SH_IDLE) return SH_STAY;
    if (!primary && key=='F' && s->source==SH_DESKTOP) {
        s->crop=(ShotRect){0,0,s->width,s->height};
        s->selected=1; s->hidden=0; s->candidate=0; s->notice=NULL;
    }
    if (!s->selected) return SH_STAY;
    if (key==13 || (primary && key=='C')) return SH_COPY;
    if (primary && key=='Z') return sh_action(s,SH_UNDO);
    if (primary && key=='S') return SH_SAVE;
    if (!primary && key=='A') return sh_action(s,SH_ARROW);
    if (!primary && key=='R') return sh_action(s,SH_RECT);
    if (!primary && key=='P') return sh_action(s,SH_PEN);
    if (key==9) s->hidden=!s->hidden;
    return SH_STAY;
}
static inline ShotAction shot_down(Shot *s, ShotPoint p, int twice) {
    if (s->drag!=SH_IDLE) return SH_STAY;
    s->notice=NULL;
    s->mouse=p;
    s->initial=s->crop;
    s->anchor=sh_point(s,p);
    if (!s->selected) {
        sh_hover(s);
        s->drag=SH_SELECT;
        return SH_STAY;
    }
    s->pressed=sh_button(s,p);
    if (s->pressed) { s->drag=SH_PRESS; return SH_STAY; }
    if (twice && sh_in(sh_display(s),p) && !s->tool) return SH_COPY;
    s->edges=sh_edges(s,p);
    if (s->edges) s->drag=SH_RESIZE;
    else if (sh_in(sh_display(s),p)) {
        if (s->tool) {
            if (s->count==512 || s->used+2>65536) {
                s->notice="标注已达上限，请先撤销"; return SH_STAY;
            }
            ShotMark *m=&s->marks[s->count++];
            *m=(ShotMark){s->tool,s->used,2,sh_color(s),sh_width(s)/s->zoom};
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
    if (s->drag==SH_IDLE || s->drag==SH_PRESS) {
        if (s->selected) return sh_button(s,previous)!=sh_button(s,p);
        uintptr_t before=s->candidate;
        float width=s->crop.w;
        sh_hover(s);
        return before!=s->candidate || !width;
    }
    ShotPoint q=sh_point(s,p);
    ShotRect r=s->initial;
    float dx=roundf(q.x-s->anchor.x), dy=roundf(q.y-s->anchor.y);
    if (s->drag==SH_SELECT) {
        if (s->candidate && fabsf(dx)<3*s->dpi && fabsf(dy)<3*s->dpi) return 0;
        s->candidate=0;
        s->crop=sh_span(s->anchor,q);
    } else if (s->drag==SH_MOVE) {
        s->crop.x=sh_clamp(r.x+dx,0,s->iw-r.w);
        s->crop.y=sh_clamp(r.y+dy,0,s->ih-r.h);
    } else if (s->drag==SH_RESIZE) {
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
        if (m->tool==SH_PEN) {
            ShotPoint last=s->points[s->used-1];
            if (hypotf(q.x-last.x,q.y-last.y)*s->zoom < .7f*s->dpi) return 0;
            if (s->used==65536) { s->notice="画笔已达上限，请先撤销"; return 1; }
            ++m->count; ++s->used;
        }
        s->points[s->used-1]=q;
    }
    return 1;
}
static inline ShotAction shot_up(Shot *s, ShotPoint p) {
    ShotDrag drag=s->drag;
    if (drag==SH_IDLE) return SH_STAY;
    shot_move(s,p);
    s->drag=SH_IDLE;
    if (drag==SH_PRESS && sh_button(s,p)==s->pressed) return sh_action(s,s->pressed);
    if (drag==SH_SELECT) {
        if (s->candidate) return SH_OPEN_WINDOW;
        if (s->crop.w<2 || s->crop.h<2) { sh_hover(s); return SH_STAY; }
        s->crop.x=roundf(s->crop.x); s->crop.y=roundf(s->crop.y);
        s->crop.w=roundf(s->crop.w); s->crop.h=roundf(s->crop.h);
        s->selected=1;
    } else if (drag==SH_INK) {
        ShotPoint q=s->points[s->used-1];
        if (s->tool!=SH_PEN && hypotf(q.x-s->anchor.x,q.y-s->anchor.y)*s->zoom<2*s->dpi) sh_undo(s);
    }
    return SH_STAY;
}
