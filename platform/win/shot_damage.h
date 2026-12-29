#pragma once
#include "../shot_mosaic.h"

static inline ShotRect shot_pad(ShotRect r, float pad) {
    return (ShotRect){r.x-pad,r.y-pad,r.w+2*pad,r.h+2*pad};
}

// Include both endpoints of each edge, even when dragging across the anchor.
static inline void shot_edge_damage(ShotRect a, ShotRect b, float pad, ShotRect out[4]) {
    float left=fminf(a.x,b.x), top=fminf(a.y,b.y);
    float right=fmaxf(a.x+a.w,b.x+b.w), bottom=fmaxf(a.y+a.h,b.y+b.h);
    float inner_right=fminf(a.x+a.w,b.x+b.w), inner_bottom=fminf(a.y+a.h,b.y+b.h);
    out[0]=(ShotRect){left,top,right-left,fabsf(a.y-b.y)};
    out[1]=(ShotRect){left,inner_bottom,right-left,bottom-inner_bottom};
    out[2]=(ShotRect){left,top,fabsf(a.x-b.x),bottom-top};
    out[3]=(ShotRect){inner_right,top,right-inner_right,bottom-top};
    for (int i=0;i<4;i++) out[i]=shot_pad(out[i],pad);
}

static inline void shot_drag_damage(ShotRect a, ShotRect b, float u, ShotRect out[6]) {
    shot_edge_damage(a,b,2*u,out);
    // Cover either position of the label (above the edge or inside the box),
    // including the horizontal clamp near the monitor boundaries.
    out[4]=(ShotRect){a.x-120*u,a.y-32*u,240*u,64*u};
    out[5]=(ShotRect){b.x-120*u,b.y-32*u,240*u,64*u};
    out[4]=shot_pad(out[4],2*u);
    out[5]=shot_pad(out[5],2*u);
}

static inline ShotRect shot_screen_span(const Shot *s, ShotPoint a, ShotPoint b, float pad) {
    ShotRect r=sh_span(a,b);
    return shot_pad((ShotRect){s->ox+r.x*s->zoom,s->oy+r.y*s->zoom,r.w*s->zoom,r.h*s->zoom},pad);
}

// Called only for a move that changes something visible. Zero requests a
// full repaint, including for a change to an error message.
static inline int shot_motion_damage(const Shot *s, ShotRect crop, ShotPoint mouse,
                                     ShotPoint last, ShotRect out[7]) {
    float u=sh_unit(s);
    if (s->notice || s->editing) return 0;
    if (!s->selected) {
        int n=0;
        if (crop.x!=s->crop.x || crop.y!=s->crop.y || crop.w!=s->crop.w || crop.h!=s->crop.h) {
            shot_drag_damage(crop,s->crop,u,out);
            n=6;
        }
        if (sh_full_hit(s,mouse)!=sh_full_hit(s,s->mouse))
            out[n++]=shot_pad(sh_full_button(s),2*u);
        return n;
    }
    if (s->drag==SH_MOVE || s->drag==SH_RESIZE) {
        if (sh_mosaic_end(s)) return 0; // cropped tiles may change throughout
        shot_drag_damage(crop,s->crop,u,out);
        return 6;
    }
    if (s->drag==SH_IDLE || s->drag==SH_PRESS) {
        int n=0;
        if (sh_button(s,mouse)!=sh_button(s,s->mouse))
            out[n++]=shot_pad(sh_bar(s),48*u+2); // includes tooltips
        if (s->tool==SH_MOSAIC && s->mosaic_brush) {
            float pad=2*sh_mosaic_step(s)*s->zoom+3*u+2;
            out[n++]=shot_pad((ShotRect){mouse.x,mouse.y,0,0},pad);
            out[n++]=shot_pad((ShotRect){s->mouse.x,s->mouse.y,0,0},pad);
        }
        return n;
    }
    if (s->drag!=SH_INK || !s->count) return 0;
    const ShotMark *m=&s->marks[s->count-1];
    ShotPoint next=s->points[s->used-1];
    float w=m->width*s->zoom;
    if (m->tool==SH_PEN || m->brush) {
        out[0]=shot_screen_span(s,last,next,(m->brush?2*w:w)+3);
        return 1;
    }
    if (m->tool==SH_RECT) {
        shot_edge_damage(shot_screen_span(s,s->anchor,last,0),
                         shot_screen_span(s,s->anchor,next,0),w+3,out);
        return 4;
    }
    if (m->tool==SH_ARROW) {
        float pad=3*w+3;
        out[0]=shot_screen_span(s,s->anchor,last,pad);
        out[1]=shot_screen_span(s,s->anchor,next,pad);
        return 2;
    }
    return 0;
}

// Only extend the exact preview that preceded this pointer move. Revisited
// cells are already uniform and opaque, so averaging them again is lossless.
static inline int shot_extend_brush(ShotRaster raster, const Shot *s, unsigned revision) {
    if (!raster.data || s->drag!=SH_INK || !s->count || s->mosaic_revision!=revision+1) return 0;
    ShotMark tail=s->marks[s->count-1];
    if (tail.tool!=SH_MOSAIC || !tail.brush || tail.count<3) return 0;
    tail.first+=tail.count-2;
    tail.count=2;
    return sh_mosaic_stroke(raster,s,&tail);
}
