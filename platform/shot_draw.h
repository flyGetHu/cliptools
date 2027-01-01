// Both native canvases implement sh_fill, sh_path, sh_label, sh_text, sh_push_clip
// and sh_pop_clip. The bitmap passes in shot_mosaic.h interleave vector runs and mosaics.
#pragma once
#include "shot_mosaic.h"
#include <stdio.h>

static inline void sh_stroke(ShCanvas *c, const ShotPoint *points, unsigned n, float width, unsigned color,
                             float x, float y, float scale, int solid) {
    // Split long strokes without a second, full-size point array.
    ShotPoint run[256];
    while (n>1) {
        unsigned count=n>256?256:n;
        for (unsigned i=0;i<count;++i)
            run[i]=(ShotPoint){x+scale*points[i].x,y+scale*points[i].y};
        sh_path(c,run,count,width*scale,color,solid);
        points+=count-1;
        n-=count-1;
    }
}
static inline void sh_box(ShCanvas *c, ShotRect r, float line, unsigned color) {
    ShotPoint box[]={{r.x,r.y},{r.x+r.w,r.y},{r.x+r.w,r.y+r.h},{r.x,r.y+r.h},{r.x,r.y}};
    sh_path(c,box,5,line,color,0);
}
static inline void sh_marks(ShCanvas *c, const Shot *s, unsigned start, unsigned end, float x, float y, float k) {
    for (unsigned i=start; i<end; ++i) {
        const ShotMark *m=&s->marks[i];
        const ShotPoint *p=&s->points[m->first];
        unsigned color=0xff000000 | m->rgb;
        float w=m->width;
        if (m->tool==SH_TEXT) {
            sh_text(c,(ShotPoint){x+p->x*k,y+p->y*k},s->text+m->offset,m->count,w*k,color);
        } else if (m->tool==SH_RECT) {
            ShotRect r=sh_span(p[0],p[1]);
            sh_box(c,(ShotRect){x+r.x*k,y+r.y*k,r.w*k,r.h*k},w*k,color);
        } else if (m->tool==SH_ARROW) {
            float dx=p[1].x-p[0].x, dy=p[1].y-p[0].y;
            float length=hypotf(dx,dy);
            if (length<.1f) continue;
            float head=fminf(w*5,length*.47f);
            dx*=head/length; dy*=head/length;
            ShotPoint tail={p[1].x-dx,p[1].y-dy};
            ShotPoint shaft[]={p[0],tail};
            ShotPoint tip[]={p[1],{tail.x-dy*.44f,tail.y+dx*.44f},
                            {tail.x+dy*.44f,tail.y-dx*.44f}};
            sh_stroke(c,shaft,2,w,color,x,y,k,0);
            sh_stroke(c,tip,3,0,color,x,y,k,1);
        } else if (m->count==2) {
            float d=w*k;
            sh_fill(c,(ShotRect){x+k*p->x-d*.5f,y+k*p->y-d*.5f,d,d},d*.5f,color);
        } else sh_stroke(c,p,m->count,w,color,x,y,k,0);
    }
}

static inline void sh_icon(ShCanvas *c, const Shot *s, ShotButton b, float x, float y, float u) {
    unsigned fg=b==SH_UNDO && !s->count && !s->editing ? 0xff8391a9:
                b==s->tool ? 0xffaecbff:0xffedf2fa;
    float d=1.8f;
    ShotPoint arrow[]={{-7,7},{7,-7},{-3,-7},{7,-7},{7,3}};
    ShotPoint pen[]={{-8,8},{-7,3},{4,-8},{8,-4},{-3,7},{-8,8}};
    ShotPoint type[]={{-7,-4},{-7,-7},{7,-7},{7,-4},{0,-7},{0,7},{-4,7},{4,7}};
    ShotPoint undo[]={{-3,-8},{-8,-3},{-3,2},{-8,-3},{3,-3},{6,-2},{8,1},{8,4},{5,7},{-2,7}};
    ShotPoint disk[]={{-6,-1},{0,5},{6,-1},{0,5},{0,-8}};
    ShotPoint cross[]={{-6,-6},{6,6},{6,-6},{-6,6}};
    ShotPoint check[]={{-8,0},{-2,6},{8,-6}};
    switch (b) {
        case SH_ARROW: sh_stroke(c,arrow,5,d,fg,x,y,u,0); break;
        case SH_RECT: sh_box(c,(ShotRect){x-8*u,y-6*u,16*u,12*u},d*u,fg); break;
        case SH_PEN: sh_stroke(c,pen,6,d,fg,x,y,u,0); break;
        case SH_TEXT:
            sh_stroke(c,type,4,d,fg,x,y,u,0);
            sh_stroke(c,type+4,2,d,fg,x,y,u,0);
            sh_stroke(c,type+6,2,d,fg,x,y,u,0);
            break;
        case SH_MOSAIC: {
            static const unsigned tiles[]={0xff97a7bd,0xfff0f4fc,0xff7289a6,
                                           0xfff0f4fc,0xff7289a6,0xffc8d7ec,
                                           0xff7289a6,0xffc8d7ec,0xfff0f4fc};
            for (int i=0;i<9;++i)
                sh_fill(c,(ShotRect){x+((i%3)*6-8.5f)*u,y+((i/3)*6-8.5f)*u,5*u,5*u},0,tiles[i]);
            break;
        }
        case SH_COLOR:
            if (s->tool==SH_MOSAIC) {
                sh_label(c,(ShotRect){x-17*u,y-15*u,34*u,30*u},s->mosaic_brush?"涂抹":"框选",12*u);
                break;
            }
            sh_fill(c,(ShotRect){x-9*u,y-9*u,18*u,18*u},9*u,0xffffffff);
            sh_fill(c,(ShotRect){x-8*u,y-8*u,16*u,16*u},8*u,0xff000000|sh_color(s));
            break;
        case SH_WIDTH: {
            if (s->tool==SH_MOSAIC) {
                static const char *const sizes[]={"小","中","大"};
                sh_label(c,(ShotRect){x-15*u,y-15*u,30*u,30*u},sizes[s->mosaic_size],14*u);
                break;
            }
            if (s->tool==SH_TEXT) {
                static const char *const sizes[]={"14","20","28"};
                sh_label(c,(ShotRect){x-15*u,y-15*u,30*u,30*u},sizes[s->font],14*u);
                break;
            }
            float w=(1.5f+s->weight*1.5f)*u;
            sh_fill(c,(ShotRect){x-9*u,y-w*.5f,18*u,w},w*.5f,fg);
            break;
        }
        case SH_UNDO: sh_stroke(c,undo,9,d,fg,x,y,u,0); break;
        case SH_DISK:
            sh_stroke(c,disk,5,d,fg,x,y-u,u,0);
            sh_fill(c,(ShotRect){x-8*u,y+7*u,16*u,2*u},u,fg);
            break;
        case SH_TACK: {
            ShotPoint pin[]={{-5,-8},{5,-8},{4,-7},{4,-2},{7,2},{-7,2},{-4,-2},{-4,-7},{-5,-8},{0,2},{0,9}};
            sh_stroke(c,pin,9,d,fg,x,y,u,0);
            sh_stroke(c,pin+9,2,d,fg,x,y,u,0);
            break;
        }
        case SH_EXIT:
            sh_stroke(c,cross,2,d,fg,x,y,u,0);
            sh_stroke(c,cross+2,2,d,fg,x,y,u,0);
            break;
        case SH_DONE: sh_stroke(c,check,3,2.3f,0xffffffff,x,y,u,0); break;
        default: break;
    }
}

static inline void sh_pill(ShCanvas *c, ShotRect r, const char *label, float u) {
    sh_fill(c,r,7*u,0xf51e2430);
    sh_label(c,r,label,13*u);
}
static inline void sh_controls(ShCanvas *c, const Shot *s, ShotRect r, float u) {
    const unsigned brand=0xff47bcff;
    if (s->source==SH_DESKTOP) {
        sh_box(c,r,1.5f*u,brand);
        if (sh_crop_controls(s) && s->drag==SH_IDLE) {
            for (int j=0;j<3;++j) for (int i=0;i<3;++i) {
                if (i==1 && j==1) continue;
                float x=r.x+i*.5f*r.w, y=r.y+j*.5f*r.h;
                sh_fill(c,(ShotRect){x-4*u,y-4*u,8*u,8*u},4*u,brand);
                sh_fill(c,(ShotRect){x-3*u,y-3*u,6*u,6*u},3*u,0xffffffff);
            }
        }
    }
    if (s->drag!=SH_INK && (s->drag!=SH_IDLE || r.y>32*u || !s->selected)) {
        char text[48];
        snprintf(text,sizeof text,"%d × %d",(int)s->crop.w,(int)s->crop.h);
        float x=sh_clamp(r.x,6*u,s->width-120*u);
        float y=r.y>32*u?r.y-32*u:r.y+7*u;
        sh_pill(c,(ShotRect){x,y,112*u,25*u},text,u);
    }
    if (sh_show_bar(s)) {
        ShotRect bar=sh_bar(s);
        sh_fill(c,(ShotRect){bar.x-u,bar.y,bar.w+2*u,bar.h+3*u},12*u,0x42000000);
        sh_fill(c,bar,11*u,0xff1e2430);
        ShotButton hover=sh_button(s,s->mouse);
        for (int i=0;i<SH_DONE;++i) {
            ShotButton b=(ShotButton)(i+1);
            float x=bar.x+(22+36*i)*u, y=bar.y+22*u;
            if (b==SH_COLOR || b==SH_DISK) sh_fill(c,(ShotRect){x-18*u,y-10*u,u,20*u},0,0xff465167);
            ShotRect tile={x-15*u,y-15*u,30*u,30*u};
            if (b==SH_DONE) {
                sh_fill(c,tile,7*u,b==hover?0xff245bd1:0xff2d60cc);
            } else if (b==s->tool) {
                // Keep the chosen tool recognizable without relying on hue.
                sh_fill(c,tile,7*u,0xff304570);
                sh_fill(c,(ShotRect){x-6*u,y+11*u,12*u,2*u},u,0xffaecbff);
            } else if (b==hover && (b!=SH_UNDO || s->count || s->editing)) {
                sh_fill(c,tile,7*u,b==SH_EXIT?0xff793441:0xff394354);
            }
            sh_icon(c,s,b,x,y,u);
        }
        if (hover) {
            static const char *const tips[]={"","箭头  A","矩形  R","画笔  P","文字  T","马赛克  M","切换颜色","切换粗细",
                "撤销","保存 PNG","钉住  B","取消","复制  Enter"};
            const char *tip=tips[hover];
            if (hover==SH_RECT && s->source==SH_DESKTOP) tip="矩形 R · 空格移选区";
            if (hover==SH_COLOR && s->tool==SH_MOSAIC) tip=s->mosaic_brush?"切换到框选":"切换到涂抹";
            if (hover==SH_WIDTH && s->tool==SH_MOSAIC) tip="切换颗粒大小";
            if (hover==SH_WIDTH && s->tool==SH_TEXT) tip="切换字号";
            if (hover==SH_UNDO && s->editing) tip="取消文字";
            if (hover==SH_TACK && s->editing) tip="确认并钉住";
            if (hover==SH_DONE && s->editing) tip="确认并复制";
            float width=(hover==SH_RECT && s->source==SH_DESKTOP ? 154:104)*u;
            float x=sh_clamp(bar.x+(22+36*(hover-1))*u-width/2,4*u,s->width-width-4*u);
            float y=bar.y>38*u ? bar.y-34*u : bar.y+bar.h+6*u;
            sh_pill(c,(ShotRect){x,y,width,27*u},tip,u);
        }
    }
}
static inline void sh_mosaic_outline(ShCanvas *c, const Shot *s, float u) {
    ShotRect area;
    if (s->mosaic_brush) {
        if (s->drag!=SH_IDLE || sh_button(s,s->mouse) || !sh_in(sh_display(s),s->mouse)) return;
        ShotPoint p=sh_point(s,s->mouse);
        int step=sh_mosaic_step(s);
        area=(ShotRect){((int)p.x/step-1)*step,((int)p.y/step-1)*step,3*step,3*step};
    } else {
        if (s->drag!=SH_INK) return;
        area=sh_span(s->anchor,s->points[s->used-1]);
    }
    ShotRect box={s->ox+s->zoom*area.x,s->oy+s->zoom*area.y,s->zoom*area.w,s->zoom*area.h};
    sh_box(c,box,3*u,0xff233047);
    sh_box(c,box,u,0xffffffff);
}
static inline void sh_preview_error(ShCanvas *c, const Shot *s) {
    float u=sh_unit(s);
    sh_pill(c,(ShotRect){(s->width-300*u)/2,18*u,300*u,33*u},"马赛克预览失败，请撤销后重试",u);
}
static inline void sh_overlay(ShCanvas *c, const Shot *s) {
    ShotRect r=sh_display(s);
    float u=sh_unit(s);
    const unsigned shade=0x8208101f;
    if (s->source==SH_DESKTOP) {
        sh_fill(c,(ShotRect){0,0,s->width,r.y},0,shade);
        sh_fill(c,(ShotRect){0,r.y+r.h,s->width,s->height-r.y-r.h},0,shade);
        sh_fill(c,(ShotRect){0,r.y,r.x,r.h},0,shade);
        sh_fill(c,(ShotRect){r.x+r.w,r.y,s->width-r.x-r.w,r.h},0,shade);
    }
    if (s->count || s->tool==SH_MOSAIC) {
        sh_push_clip(c,r);
        sh_marks(c,s,sh_mosaic_end(s),s->count,s->ox,s->oy,s->zoom);
        if (s->tool==SH_MOSAIC) sh_mosaic_outline(c,s,u);
        sh_pop_clip(c);
    }
    // Tab hides the tools, never a failure or a pending discard.
    if (!s->hidden) sh_controls(c,s,r,u);
    if (sh_full_visible(s)) {
        ShotRect full=sh_full_button(s);
        sh_pill(c,(ShotRect){full.x-268*u,full.y,260*u,full.h},"单击窗口 · 拖动框选 · Esc 取消",u);
        sh_fill(c,full,7*u,sh_full_hit(s,s->mouse)?0xff245bd1:0xff2d60cc);
        sh_label(c,full,"全屏  F",13*u);
    } else if (s->notice || s->editing) {
        const char *text=s->notice?s->notice:"Enter 确认，再按复制 · Shift+Enter 换行 · Esc 取消";
        float y=s->editing && s->anchor.y*s->zoom+s->oy<65*u ? s->height-96*u:18*u;
        if (s->editing && sh_bar(s).y<56*u) y=66*u;
        sh_pill(c,(ShotRect){(s->width-344*u)/2,y,344*u,33*u},text,u);
    }
}
