// Synthetic pointer sessions only. Does not create a display or touch the clipboard.
#include "../platform/shot.h"
#include "../platform/win/shot_damage.h"
#include <assert.h>

typedef struct {
    int paths, fills, depth, labels, blocks;
    ShotPoint a, b, origin;
    float size;
    unsigned color, length;
    const uint16_t *text;
    const char *label;
} ShCanvas;
static void sh_fill(ShCanvas *c, ShotRect r, float radius, unsigned color) {
    assert(isfinite(r.x+r.w+r.y+r.h+radius) && color); c->fills++;
}
static void sh_path(ShCanvas *c, const ShotPoint *p, unsigned count, float w, unsigned color, int filled) {
    assert(count>=2 && count<=256 && (w>0 || filled) && color);
    c->a=p[0]; c->b=p[count-1]; c->paths++;
}
static void sh_label(ShCanvas *c, ShotRect r, const char *text, float size) {
    assert(*text && r.w>0 && size>0); c->labels++; c->label=text;
}
static void sh_text(ShCanvas *c, ShotPoint p, const uint16_t *text, unsigned n, float size, unsigned color) {
    assert(n && n<=SH_TEXT_LIMIT && size>0 && (color>>24)==255);
    c->blocks++;
    c->origin=p; c->text=text; c->length=n; c->size=size; c->color=color;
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
    assert(shot_key(s,13,0)==SH_STAY && shot_key(s,'B',0)==SH_STAY);
    ShotRect scaled=sh_pin_frame((ShotRect){-400,100,200,80},(ShotPoint){200,80},(ShotPoint){-350,120},2);
    assert(scaled.x==-450 && scaled.y==80 && scaled.w==400 && scaled.h==160);
    assert(sh_pin_scale(4,1)==4 && sh_pin_scale(.1f,-1)==.1f);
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
    s->space=1;
    drag(s,400,300,-50,10);
    s->space=0;
    assert(s->crop.x==0 && s->crop.y==0);
    drag(s,620,510,9000,9000);
    assert(s->crop.w==1600 && s->crop.h==1000);
    assert(shot_key(s,27,0)==SH_BACK);
    assert(shot_key(s,27,0)==SH_CANCEL);
}
static void default_rectangle(Shot *s, float dpi) {
    shot_init(s,1600,1000,dpi);
    drag(s,100,100,700,500);
    ShotPoint p={300,250};
    assert(s->tool==SH_RECT && !sh_move_cursor(s));
    drag(s,500,400,220,200);
    assert(s->count==1 && s->marks[0].tool==SH_RECT && s->crop.x==100);
    assert(shot_key(s,'Z',1)==SH_STAY && !s->count && s->tool==SH_RECT);
    s->space=1;
    assert(sh_move_cursor(s));
    assert(shot_down(s,p,0)==SH_STAY && s->drag==SH_MOVE);
    s->space=0;
    assert(shot_up(s,(ShotPoint){340,270})==SH_STAY);
    assert(s->crop.x==140 && s->crop.y==120 && !s->count && s->tool==SH_RECT);
    drag(s,140,120,120,110);
    assert(s->crop.w==620 && s->crop.h==410 && !s->count);
    drag(s,250,200,440,370);
    assert(s->count==1 && s->tool==SH_RECT);
    // The first click of a double-click must not add an empty rectangle.
    drag(s,p.x,p.y,p.x,p.y);
    assert(shot_down(s,p,1)==SH_COPY && s->count==1 && s->used==2);
    assert(press(s,SH_RECT)==SH_STAY && s->tool==SH_NONE);
    assert(shot_key(s,'A',0)==SH_STAY && s->tool==SH_ARROW);
    s->space=1;
    shot_down(s,p,0);
    shot_move(s,(ShotPoint){400,350});
    assert(shot_key(s,27,0)==SH_STAY && s->crop.x==120 && s->crop.y==110);
    assert(s->count==1 && s->tool==SH_ARROW);
    shot_source(s,SH_WINDOW,600,400);
    assert(!s->space && s->tool==SH_RECT);
    drag(s,620,390,850,520);
    assert(s->count==1 && shot_down(s,(ShotPoint){650,400},1)==SH_COPY);
    shot_source(s,SH_HISTORY,600,400);
    assert(!s->tool);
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
    sh_marks(&out,s,0,s->count,-s->crop.x,-s->crop.y,1);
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
    assert(press(s,SH_TACK)==SH_PIN && shot_key(s,'B',0)==SH_PIN);
    assert(shot_key(s,'B',1)==SH_STAY);
    assert(press(s,SH_EXIT)==SH_CANCEL);
    assert(shot_key(s,27,0)==SH_STAY && s->count==1 && !s->tool && s->notice);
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
    assert(shot_key(s,27,0)==SH_STAY && s->count==1 && !s->tool && s->notice);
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
static void text_marks(Shot *s) {
    shot_init(s,800,600,1);
    assert(shot_key(s,'T',0)==SH_STAY && s->tool==SH_NONE);
    drag(s,40,60,600,400);
    assert(press(s,SH_TEXT)==SH_STAY && s->tool==SH_TEXT);
    assert(shot_down(s,(ShotPoint){680,160},0)==SH_STAY && !s->editing);
    assert(shot_down(s,(ShotPoint){120,150},0)==SH_EDIT && s->editing);
    assert(shot_up(s,s->mouse)==SH_STAY && !s->count);
    assert(shot_key(s,'F',0)==SH_STAY && s->crop.w==560);
    assert(shot_key(s,'T',0)==SH_STAY && s->tool==SH_TEXT);
    assert(shot_key(s,'C',1)==SH_STAY && shot_key(s,'Z',1)==SH_STAY);
    assert(press(s,SH_COLOR)==SH_EDIT && press(s,SH_WIDTH)==SH_EDIT);
    assert(sh_font(s)==28 && s->weight==1 && s->editing);
    assert(shot_key(s,13,0)==SH_CONFIRM);
    const uint16_t sample[]={0x6587,0x5b57,'\r','\n','A',0xd83d,0xde03};
    assert(sh_commit_text(s,sample,7,90,76));
    assert(!s->editing && s->count==1 && s->used==1 && s->chars==6);
    ShCanvas c={0};
    sh_marks(&c,s,0,s->count,-s->crop.x,-s->crop.y,1);
    assert(c.blocks==1 && c.length==6 && c.text[2]=='\n' && c.text[5]==0xde03);
    assert(c.origin.x==80 && c.origin.y==90 && c.size==28 && c.color==(0xff000000|sh_color(s)));
    assert(shot_down(s,(ShotPoint){599,399},1)==SH_EDIT);
    ShotRect empty=sh_edit_box(s,0,0),longDraft=sh_edit_box(s,90,3000);
    assert(empty.y+empty.h<sh_bar(s).y && longDraft.y+longDraft.h<sh_bar(s).y);
    ShotRect box=sh_edit_box(s,90,76);
    assert(box.x+box.w<=s->width && box.y+box.h<=s->height);
    assert(shot_key(s,'B',0)==SH_STAY && press(s,SH_TACK)==SH_PIN && sh_end_edit(SH_PIN));
    assert(press(s,SH_DISK)==SH_SAVE);
    assert(!sh_commit_text(s,sample,7,800,76) && s->notice && s->editing && s->count==1);
    assert(!sh_commit_text(s,sample,SH_TEXT_LIMIT+1,90,76) && s->editing);
    assert(press(s,SH_DONE)==SH_COPY && sh_commit_text(s,sample,7,90,76));
    assert(s->points[1].x==510 && s->points[1].y==324);
    assert(shot_down(s,(ShotPoint){225,260},0)==SH_EDIT);
    assert(shot_key(s,27,0)==SH_DISCARD && sh_commit_text(s,NULL,0,0,0));
    assert(!s->editing && s->count==2 && s->chars==12);
    assert(shot_down(s,(ShotPoint){120,150},0)==SH_EDIT);
    assert(press(s,SH_RECT)==SH_CONFIRM && sh_commit_text(s,(uint16_t[]){' ',0x3000},2,1,1));
    assert(!s->editing && s->tool==SH_RECT && s->count==2);
    drag(s,70,70,400,330);
    shot_key(s,'Z',1);
    assert(s->count==2 && s->used==2 && s->chars==12);
    press(s,SH_UNDO);
    assert(s->count==1 && s->used==1 && s->chars==6);
    press(s,SH_UNDO);
    assert(!s->count && !s->used && !s->chars);

    shot_init(s,1600,1000,2);
    shot_source(s,SH_HISTORY,5120,2880);
    shot_key(s,'T',0);
    assert(shot_down(s,(ShotPoint){800,500},0)==SH_EDIT);
    assert(shot_down(s,(ShotPoint){20,30},0)==SH_CONFIRM && sh_commit_text(s,sample,7,90,76));
    ShCanvas preview={0},png={0};
    sh_overlay(&preview,s);
    sh_marks(&png,s,0,s->count,0,0,1);
    assert(preview.blocks==1 && preview.origin.x==800 && preview.origin.y==500);
    assert(png.origin.x==2560 && png.origin.y==1440 && fabsf(png.size*s->zoom-40)<.001f);
    assert(shot_down(s,(ShotPoint){800,500},0)==SH_EDIT);
    s->chars=SH_TEXT_CAPACITY-1;
    assert(!sh_commit_text(s,sample,7,90,76) && s->count==1 && s->chars==SH_TEXT_CAPACITY-1);
    shot_source(s,SH_DESKTOP,1600,1000);
    assert(!s->editing && !s->chars && !s->count);
}
static void protect_annotations(Shot *s, ShotSource source) {
    shot_init(s,1920,1080,1);
    if (source==SH_DESKTOP) drag(s,100,100,700,500);
    else shot_source(s,source,600,400);
    ShotRect r=sh_display(s);
    if (source==SH_HISTORY) shot_key(s,'R',0);
    assert(s->tool==SH_RECT);
    drag(s,r.x+40,r.y+40,r.x+250,r.y+210);
    shot_key(s,'T',0);
    assert(shot_down(s,(ShotPoint){r.x+50,r.y+50},0)==SH_EDIT);
    assert(sh_commit_text(s,(uint16_t[]){'A'},1,24,28));
    assert(shot_key(s,'F',0)==SH_STAY && s->source==source);
    assert(shot_key(s,13,0)==SH_COPY && s->crop.w==600 && s->crop.h==400);
    assert(s->crop.x==(source==SH_DESKTOP ? 100:0));
    assert(shot_key(s,27,0)==SH_STAY && !s->tool && s->selected);
    assert(s->count==2 && s->chars==1 && s->notice);
    // An intervening action disarms the discard warning without losing undo.
    assert(shot_key(s,'Z',1)==SH_STAY && s->count==1 && !s->chars && !s->notice);
    assert(shot_key(s,27,0)==SH_STAY && s->count==1 && s->notice);
    drag(s,r.x+100,r.y+100,r.x+100,r.y+100);
    assert(!s->notice && shot_key(s,27,0)==SH_STAY && s->count==1);
    assert(shot_key(s,27,0)==(source==SH_HISTORY ? SH_CANCEL:SH_BACK));
}
static void hidden_feedback(Shot *s) {
    shot_init(s,1920,1080,1);
    shot_key(s,'F',0);
    shot_key(s,9,0);
    shot_key(s,'T',0);
    assert(shot_down(s,(ShotPoint){1850,1030},0)==SH_EDIT);
    assert(sh_commit_text(s,(uint16_t[]){'A'},1,20,24));
    assert(s->hidden && !sh_show_bar(s));
    for (int save=0;save<2;save++) {
        assert(shot_key(s,save?'S':'C',1)==(save?SH_SAVE:SH_COPY));
        s->notice=save?"save failed":"copy failed";
        ShCanvas c={0};
        sh_overlay(&c,s);
        assert(c.labels==1 && c.label==s->notice && c.blocks==1 && s->count==1);
    }
    assert(shot_key(s,27,0)==SH_STAY && s->notice);
    ShCanvas warning={0};
    sh_overlay(&warning,s);
    assert(warning.label==s->notice && s->count==1);
}
static void full_button(Shot *s, float dpi) {
    shot_init(s,1600,1000,dpi);
    ShotRect r=sh_full_button(s);
    ShotPoint p={r.x+r.w/2,r.y+r.h/2};
    ShCanvas c={0};
    sh_overlay(&c,s);
    assert(sh_full_hit(s,p) && strstr(c.label,"全屏"));
    drag(s,p.x,p.y,10,400);
    assert(!s->selected);
    shot_down(s,p,0);
    assert(shot_key(s,27,0)==SH_STAY && shot_up(s,p)==SH_STAY && !s->selected);
    drag(s,p.x,p.y,p.x,p.y);
    assert(s->selected && s->tool==SH_RECT && s->crop.w==1600 && s->crop.h==1000 && !sh_full_hit(s,p));
    assert(shot_down(s,p,1)==SH_STAY && shot_up(s,p)==SH_STAY);
    assert(shot_key(s,13,0)==SH_COPY);
    shot_init(s,1600,1000,dpi);
    drag(s,30,300,600,500);
    assert(!sh_full_hit(s,p));
    drag(s,p.x,p.y,p.x,p.y);
    assert(s->crop.w==570 && s->crop.h==200);
}
static void mosaic(Shot *s) {
    shot_init(s,800,600,1);
    assert(shot_key(s,'M',0)==SH_STAY && !s->tool);
    drag(s,30,50,330,230);
    assert(shot_key(s,'M',1)==SH_STAY && s->tool==SH_RECT);
    assert(press(s,SH_MOSAIC)==SH_STAY && s->tool==SH_MOSAIC);
    assert(!s->mosaic_brush && sh_mosaic_step(s)==14);
    int original_color=s->color;
    drag(s,77,100,77,100);
    assert(!s->count && !s->used);
    drag(s,80,90,51,62); // reverse drag, with a one-pixel remainder
    assert(sh_mosaic_end(s)==1 && !s->marks[0].brush);
    enum { stride=304*4 };
    uint8_t *data=malloc(180*stride);
    assert(data);
    ShotRaster raster={data,stride,0};
    for (int y=0;y<180;++y) for (int x=0;x<304;++x) {
        uint8_t *p=data+y*stride+4*x;
        p[0]=x; p[1]=y; p[2]=17; p[3]=255;
    }
    assert(sh_rasterize(raster,s,1,NULL,NULL));
    for (int y=0;y<180;++y) for (int x=0;x<304;++x) {
        uint8_t *p=data+y*stride+4*x;
        if (x>=21 && x<50 && y>=12 && y<40) {
            assert(p[0]==(x<35?28:42) && p[1]==(y<26?19:33));
        } else assert(p[0]==(uint8_t)x && p[1]==y);
        assert(p[2]==17 && p[3]==255);
    }
    press(s,SH_COLOR);
    press(s,SH_WIDTH);
    assert(s->mosaic_brush && sh_mosaic_step(s)==24 && s->color==original_color && s->weight==1);
    assert(s->marks[0].width==14 && !s->marks[0].brush);
    press(s,SH_WIDTH);
    assert(sh_mosaic_step(s)==8);
    shot_down(s,(ShotPoint){50,130},0);
    assert(!shot_move(s,(ShotPoint){51,131})); // same brush cell
    shot_move(s,(ShotPoint){315,130});
    assert(shot_key(s,27,0)==SH_STAY && s->count==1 && s->used==2);
    drag(s,50,130,315,130);
    assert(s->count==2 && s->marks[1].brush && s->marks[1].width==8);
    assert(sh_rasterize(raster,s,s->count,NULL,NULL));
    // Even one long pointer jump must paint a continuous strip. Points are
    // absolute, including when the crop doesn't start on a grid line.
    for (int x=20;x<285;++x) {
        assert(data[80*stride+x*4+1]==82);
        assert(data[68*stride+x*4+1]==68);
    }
    drag(s,31,51,31,51);
    assert(sh_rasterize(raster,s,s->count,NULL,NULL) && data[1]==3);
    drag(s,300,200,500,300);
    assert(sh_rasterize(raster,s,s->count,NULL,NULL));
    assert(data[179*stride+299*4+1]!=179 && data[179*stride+300*4+1]==179);
    free(data);
    unsigned rev=s->mosaic_revision;
    shot_key(s,'Z',1);
    assert(rev!=s->mosaic_revision && s->count==3);
    shot_key(s,'A',0);
    drag(s,60,80,110,80);
    assert(s->count==4 && sh_mosaic_end(s)==3);
    press(s,SH_UNDO);
    assert(sh_mosaic_end(s)==s->count);
    shot_key(s,'M',0);
    shot_key(s,'M',0);
    assert(!s->tool);
    rev=s->mosaic_revision;
    drag(s,180,135,430,330);
    assert(s->crop.x>100 && rev!=s->mosaic_revision);
    shot_source(s,SH_HISTORY,5120,2880);
    assert(!s->count && !sh_mosaic_end(s));
    shot_key(s,'T',0);
    assert(shot_down(s,(ShotPoint){400,300},0)==SH_EDIT);
    assert(shot_key(s,'M',0)==SH_STAY && s->tool==SH_TEXT);
    assert(press(s,SH_MOSAIC)==SH_CONFIRM && sh_commit_text(s,NULL,0,0,0));
    assert(s->tool==SH_MOSAIC && !s->editing);
    drag(s,400,300,450,330);
    assert(s->points[0].x==2560 && s->points[0].y==1440);
    assert(fabsf(s->marks[0].width*s->zoom-8)<.5f);
    shot_init(s,800,600,2);
    shot_source(s,SH_WINDOW,3200,1800);
    shot_key(s,'M',0);
    drag(s,400,300,380,310);
    assert(fabsf(s->marks[0].width*s->zoom-28)<.5f);
    // Per-pixel transparency and hidden RGB must not carry through a tile.
    uint8_t straight[]={250,10,80,0, 220,60,40,255};
    uint8_t premul[]={0,0,0,0, 220,60,40,255};
    sh_tile((ShotRaster){straight,8,0},0,0,2,1);
    sh_tile((ShotRaster){premul,8,1},0,0,2,1);
    assert(!memcmp(straight,premul,8) && !memcmp(straight,straight+4,4));
    assert(straight[0]==126 && straight[1]==46 && straight[2]==36 && straight[3]==255);
}
static int damaged(const ShotRect areas[6], ShotPoint p) {
    for (int i=0;i<6;i++) if (sh_in(areas[i],p)) return 1;
    return 0;
}
static void motion_damage(Shot *s) {
    memset(s,0,sizeof *s);
    shot_init(s,3840,2160,1.5f);
    ShotRect areas[7];
    ShotPoint mouse={500,500}, last={0};
    shot_target(s,1,(ShotRect){0,0,1100,900});
    assert(shot_move(s,mouse));
    ShotRect crop=s->crop, full=sh_full_button(s);
    assert(shot_move(s,(ShotPoint){full.x+1,full.y+1}));
    assert(shot_motion_damage(s,crop,mouse,last,areas)==7);
    assert(sh_in(areas[6],s->mouse) && damaged(areas,(ShotPoint){1400,600}));
    shot_key(s,'F',0);
    ShotRect bar=sh_bar(s);
    mouse=s->mouse;
    assert(shot_move(s,(ShotPoint){bar.x+33,bar.y+33}));
    assert(shot_motion_damage(s,s->crop,mouse,last,areas)==1);
    assert(sh_in(areas[0],(ShotPoint){bar.x-30,bar.y-50}));
    assert(!sh_in(areas[0],(ShotPoint){1000,1000}));
    shot_key(s,'P',0);
    shot_down(s,(ShotPoint){100,100},0);
    assert(shot_move(s,(ShotPoint){1200,1300}));
    mouse=last=s->mouse;
    assert(shot_move(s,(ShotPoint){1204,1302}));
    assert(shot_motion_damage(s,s->crop,mouse,last,areas)==1);
    assert(sh_in(areas[0],last) && sh_in(areas[0],s->mouse) && areas[0].w<32);
    shot_key(s,27,0);
    shot_key(s,'R',0);
    shot_down(s,(ShotPoint){100,100},0);
    assert(shot_move(s,(ShotPoint){3000,1800}));
    mouse=last=s->mouse;
    assert(shot_move(s,(ShotPoint){2997,1801}));
    assert(shot_motion_damage(s,s->crop,mouse,last,areas)==4);
    for (int i=0;i<4;i++) assert(!sh_in(areas[i],(ShotPoint){1500,800}));
    assert(sh_in(areas[3],last) && sh_in(areas[1],s->mouse));
    shot_key(s,27,0);
}

static void incremental_mosaic(Shot *s) {
    memset(s,0,sizeof *s);
    shot_init(s,800,600,1.25f);
    drag(s,33,47,333,227);
    shot_key(s,'M',0);
    sh_action(s,SH_COLOR);
    shot_down(s,(ShotPoint){61,75},0);
    enum { stride=300*4, bytes=180*stride };
    uint8_t *source=malloc(bytes), *preview=malloc(bytes), *reference=malloc(bytes);
    assert(source && preview && reference);
    for (int i=0;i<bytes;i++) source[i]=(uint8_t)(i*37+i/17);
    memcpy(preview,source,bytes);
    ShotRaster raster={preview,stride,0};
    assert(sh_rasterize(raster,s,s->count,NULL,NULL));
    ShotPoint path[]={{321,209},{33,47},{180,110},{700,10},{0,400}};
    for (unsigned i=0;i<sizeof path/sizeof *path;i++) {
        unsigned revision=s->mosaic_revision;
        ShotPoint last=s->points[s->used-1], mouse=s->mouse;
        assert(shot_move(s,path[i]));
        assert(!shot_extend_brush(raster,s,revision-1));
        assert(shot_extend_brush(raster,s,revision));
        memcpy(reference,source,bytes);
        assert(sh_rasterize((ShotRaster){reference,stride,0},s,s->count,NULL,NULL));
        assert(!memcmp(preview,reference,bytes));
        ShotRect areas[7];
        assert(shot_motion_damage(s,s->crop,mouse,last,areas)==1);
        assert(sh_in(areas[0],last) && sh_in(areas[0],s->points[s->used-1]));
    }
    shot_key(s,27,0);
    assert(!shot_extend_brush(raster,s,s->mosaic_revision-1));
    free(reference); free(preview); free(source);
}

static void drag_damage(void) {
    ShotRect areas[6];
    ShotRect a={200,200,3000,1600}, b={200,200,3004,1603};
    shot_drag_damage(a,b,1.5f,areas);
    float total=0;
    for (int i=0;i<6;i++) total+=areas[i].w*areas[i].h;
    assert(total<3840*2160*.05f);
    assert(!damaged(areas,(ShotPoint){1500,800}));
    assert(damaged(areas,(ShotPoint){3202,1802}));
    assert(damaged(areas,(ShotPoint){201,153})); // size label above the crop
    // Cross the anchor, collapse an axis, move and resize near screen edges.
    ShotRect frames[]={{80,60,200,100},{80,60,0,48},{20,5,60,55},
                       {60,5,60,55},{60,5,220,170},{279,160,41,20}};
    for (unsigned i=1;i<sizeof frames/sizeof *frames;i++) {
        a=frames[i-1]; b=frames[i];
        shot_drag_damage(a,b,1.25f,areas);
        for (int y=0;y<180;y++) for (int x=0;x<320;x++) {
            ShotPoint p={x,y};
            if (sh_in(a,p)!=sh_in(b,p)) assert(damaged(areas,p));
        }
    }
    assert(damaged(areas,(ShotPoint){171,121})); // label clamped at right
}
int main(void) {
    drag_damage();
    Shot *s=calloc(1,sizeof(*s));
    assert(s);
    s->selected=1; s->iw=200; s->ih=100; s->crop=(ShotRect){190,90,10,10};
    assert(shot_crop_valid(s));
    s->crop.x=191; assert(!shot_crop_valid(s));
    s->crop.x=-1; assert(!shot_crop_valid(s));
    s->crop.x=0.5f; assert(!shot_crop_valid(s));
    s->crop.x=NAN; assert(!shot_crop_valid(s));
    window_and_region(s,1); window_and_region(s,1.25f); window_and_region(s,2);
    full_button(s,1); full_button(s,1.25f); full_button(s,2);
    default_rectangle(s,1); default_rectangle(s,1.25f); default_rectangle(s,2);
    annotate(s); history(s); text_marks(s);
    protect_annotations(s,SH_DESKTOP);
    protect_annotations(s,SH_HISTORY);
    protect_annotations(s,SH_WINDOW);
    hidden_feedback(s);
    mosaic(s);
    motion_damage(s);
    incremental_mosaic(s);
    free(s);
    return 0;
}
