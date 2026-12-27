// Synthetic pointer sessions only. Does not create a display or touch the clipboard.
#include "../platform/shot.h"
#include <assert.h>

typedef struct { int paths, fills, depth, labels; ShotPoint a, b; } ShCanvas;
static void sh_fill(ShCanvas *c, ShotRect r, float radius, unsigned color) {
    assert(isfinite(r.x+r.w+r.y+r.h+radius) && color); c->fills++;
}
static void sh_path(ShCanvas *c, const ShotPoint *p, unsigned count, float w, unsigned color, int filled) {
    assert(count>=2 && count<=256 && (w>0 || filled) && color);
    c->a=p[0]; c->b=p[count-1]; c->paths++;
}
static void sh_label(ShCanvas *c, ShotRect r, const char *text, float size) {
    assert(*text && r.w>0 && size>0); c->labels++;
}
static void sh_push_clip(ShCanvas *c, ShotRect r) { assert(r.w>0 && r.h>0); ++c->depth; }
static void sh_pop_clip(ShCanvas *c) { assert(c->depth==1); --c->depth; }
#include "../platform/shot_draw.h"

static void drag(Shot *s,float x,float y,float a,float b) {
    assert(shot_down(s,(ShotPoint){x,y},0)==SH_STAY);
    shot_move(s,(ShotPoint){a,b});
    assert(shot_up(s,(ShotPoint){a,b})==SH_STAY);
}
static ShotAction press(Shot *s, ShotButton b) {
    ShotRect bar=sh_bar(s);
    ShotPoint pt={bar.x+(22+36*(b-1))*sh_unit(s),bar.y+22*sh_unit(s)};
    assert(sh_button(s,pt)==b);
    assert(shot_down(s,pt,0)==SH_STAY);
    return shot_up(s,pt);
}
static void window_and_region(Shot *s, float dpi) {
    shot_init(s,1600,1000,dpi);
    shot_target(s,1,(ShotRect){-400,-100,800,600});
    shot_target(s,2,(ShotRect){260,200,700,700});
    ShotPoint p={300,300};
    assert(shot_move(s,p));
    assert(!shot_move(s,(ShotPoint){301,302}));
    assert(s->candidate==1 && s->crop.w==400 && s->crop.h==500);
    assert(shot_key(s,13,0)==SH_STAY);
    shot_down(s,p,0);
    assert(shot_up(s,p)==SH_OPEN_WINDOW);
    assert(!s->selected && s->candidate==1);
    shot_source(s,SH_WINDOW,5120,2880);
    assert(s->crop.w==5120 && s->zoom<1 && s->selected);
    assert(shot_key(s,27,0)==SH_BACK && s->candidate==1);
    drag(s,680,600,130,120);
    assert(s->selected && s->crop.x==130 && s->crop.y==120 && s->crop.w==550 && s->crop.h==480);
    drag(s,130,120,60,90);
    assert(s->crop.w==620 && s->crop.h==510);
    drag(s,400,300,-50,10);
    assert(s->crop.x==0 && s->crop.y==0);
    drag(s,620,510,9000,9000);
    assert(s->crop.w==1600 && s->crop.h==1000);
    assert(shot_key(s,27,0)==SH_BACK);
    assert(shot_key(s,27,0)==SH_CANCEL);
}
static void annotate(Shot *s) {
    shot_init(s,1920,1080,1);
    drag(s,40,60,750,1030);
    ShotRect bar=sh_bar(s);
    assert(bar.y+bar.h<=s->crop.y && bar.x>=0 && bar.x+bar.w<=s->width);
    assert(press(s,SH_ARROW)==SH_STAY);
    drag(s,44,70,450,300);
    assert(s->count==1 && s->marks[0].tool==SH_ARROW);
    unsigned color=s->marks[0].rgb;
    float width=s->marks[0].width;
    press(s,SH_COLOR); press(s,SH_WIDTH);
    shot_key(s,'R',0);
    drag(s,100,500,800,900);
    assert(s->points[3].x==750 && s->marks[1].rgb!=color && s->marks[1].width!=width);
    assert(s->marks[0].rgb==color && s->marks[0].width==width);
    shot_key(s,'P',0);
    shot_down(s,(ShotPoint){45,500},0);
    for (int i=0;i<600;i++) shot_move(s,(ShotPoint){46+i,500});
    shot_up(s,(ShotPoint){700,504});
    assert(s->count==3 && s->marks[2].count>600);
    ShCanvas out={0};
    sh_marks(&out,s,-s->crop.x,-s->crop.y,1);
    assert(out.paths==6 && out.b.x==660 && out.b.y==444 && !out.labels);
    ShCanvas overlay={0};
    sh_overlay(&overlay,s);
    assert(!overlay.depth && overlay.labels && overlay.paths>out.paths && overlay.fills);
    shot_key(s,9,0);
    assert(!sh_show_bar(s));
    shot_key(s,9,0);
    press(s,SH_UNDO);
    assert(s->count==2 && s->used==4);
    shot_key(s,'Z',1);
    assert(s->count==1 && s->used==2);
    assert(press(s,SH_DISK)==SH_SAVE && shot_key(s,'S',1)==SH_SAVE);
    assert(press(s,SH_DONE)==SH_COPY && shot_key(s,13,0)==SH_COPY);
    assert(press(s,SH_EXIT)==SH_CANCEL);
    assert(shot_key(s,27,0)==SH_BACK && !s->count && !s->selected);
    shot_key(s,'F',0);
    assert(s->crop.w==1920 && s->crop.h==1080 && s->selected);
    assert(shot_down(s,(ShotPoint){500,600},1)==SH_COPY);
}
static void history(Shot *s) {
    shot_init(s,1920,1080,2);
    shot_source(s,SH_HISTORY,5120,2880);
    shot_key(s,'A',0);
    drag(s,960,540,1100,500);
    assert(s->count && s->points[0].x==2560 && s->points[0].y==1440);
    shot_down(s,(ShotPoint){900,600},0);
    shot_key(s,27,0);
    assert(s->count==1 && s->drag==SH_IDLE);
    assert(shot_key(s,27,0)==SH_CANCEL);
    shot_key(s,'F',0);
    assert(s->source==SH_HISTORY && s->crop.w==5120);
    shot_source(s,SH_HISTORY,800,600);
    shot_key(s,'P',0);
    for (int i=0;i<600;i++) drag(s,800,500,850,540);
    assert(s->count==512 && s->notice);
    for (int i=0;i<600;i++) sh_undo(s);
    assert(!s->count && !s->used);
    assert(!shot_valid(-1,200) && !shot_valid(16384,16384) && shot_valid(5120,2880));
}
int main(void) {
    Shot *s=calloc(1,sizeof(*s));
    assert(s);
    window_and_region(s,1); window_and_region(s,1.25f); window_and_region(s,2);
    annotate(s); history(s);
    free(s);
    return 0;
}
