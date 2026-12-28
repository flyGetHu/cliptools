// Pixelate a cropped, top-down bitmap in place. Both preview and export use
// source pixels, never screen samples. Only the native vector passes differ.
#pragma once
#include "shot.h"

typedef struct {
    uint8_t *data;
    size_t stride;
    int premultiplied;             // RGBA on Mac, straight BGRA on Windows
} ShotRaster;

// Replace all four channels. Composite transparent pixels over neutral grey
// before averaging so hidden RGB and per-pixel alpha cannot survive a tile.
static inline void sh_tile(ShotRaster raster, int left, int top, int right, int bottom) {
    if (left>=right || top>=bottom) return;
    uint64_t sum[3]={0};
    for (int y=top;y<bottom;++y) {
        const uint8_t *p=raster.data+y*raster.stride+left*4;
        for (int x=left;x<right;++x,p+=4) {
            if (p[3]==255) {
                sum[0]+=p[0]; sum[1]+=p[1]; sum[2]+=p[2];
            } else {
                unsigned a=p[3], grey=(255-a)*32;
                for (int c=0;c<3;++c)
                    sum[c]+=(p[c]*(raster.premultiplied ? 255:a)+grey+127)/255;
            }
        }
    }
    unsigned n=(right-left)*(bottom-top);
    uint8_t color[4]={32,32,32,255};
    if (n>1) for (int c=0;c<3;++c) color[c]=(uint8_t)((sum[c]+n/2)/n);
    for (int y=top;y<bottom;++y) {
        uint8_t *p=raster.data+y*raster.stride+left*4;
        for (int x=left;x<right;++x,p+=4) memcpy(p,color,4);
    }
}

// The brush covers a 3x3 square of cells anchored to the source. Interpolate
// across skipped cells on fast drags, and average each visited tile only once.
static inline int sh_mosaic_stroke(ShotRaster raster, const Shot *s, const ShotMark *m) {
    int step=(int)m->width, cols=(s->iw+step-1)/step, rows=(s->ih+step-1)/step;
    uint8_t *seen=calloc((size_t)cols*rows,1);
    if (!seen) return 0;
    int px=0,py=0;
    for (unsigned i=0;i<m->count;++i) {
        ShotPoint p=s->points[m->first+i];
        int x=(int)p.x/step, y=(int)p.y/step;
        if (!i) { px=x; py=y; }
        int dx=x-px,dy=y-py,steps=abs(dx)>abs(dy)?abs(dx):abs(dy);
        if (i && !steps) continue;
        for (int k=i?1:0;k<=steps;++k) {
            float t=steps?(float)k/steps:0;
            int cx=px+(int)roundf(t*dx), cy=py+(int)roundf(t*dy);
            for (int b=cy-1;b<=cy+1;++b) for (int a=cx-1;a<=cx+1;++a) {
                if (a<0 || b<0 || a>=cols || b>=rows || seen[b*cols+a]) continue;
                seen[b*cols+a]=1;
                int l=a*step-(int)s->crop.x, top=b*step-(int)s->crop.y;
                sh_tile(raster,fmaxf(0,l),fmaxf(0,top),fminf(s->crop.w,l+step),fminf(s->crop.h,top+step));
            }
        }
        px=x; py=y;
    }
    free(seen);
    return 1;
}
static inline void sh_mosaic_rect(ShotRaster raster, const Shot *s, const ShotMark *m) {
    const ShotPoint *p=s->points+m->first;
    int left=fmaxf(0,floorf(fminf(p[0].x,p[1].x))-s->crop.x);
    int top=fmaxf(0,floorf(fminf(p[0].y,p[1].y))-s->crop.y);
    int right=fminf(s->crop.w,ceilf(fmaxf(p[0].x,p[1].x))-s->crop.x);
    int bottom=fminf(s->crop.h,ceilf(fmaxf(p[0].y,p[1].y))-s->crop.y);
    int step=(int)m->width;
    // Merge small remainders into the last block instead of leaving thin strips.
    for (int y=top;y<bottom;) {
        int b=bottom-y<step+step/2 ? bottom:y+step;
        for (int x=left;x<right;) {
            int r=right-x<step+step/2 ? right:x+step;
            sh_tile(raster,x,y,r,b);
            x=r;
        }
        y=b;
    }
}

typedef int (*ShotVectors)(void *context, const Shot *s, unsigned start, unsigned end);
static inline int sh_rasterize(ShotRaster raster, const Shot *s, unsigned end,
                               ShotVectors vectors, void *context) {
    // Draw consecutive vector marks together. A mosaic covers earlier marks
    // (including text), while later annotations stay sharp.
    for (unsigned i=0;i<end;) {
        const ShotMark *m=&s->marks[i];
        if (m->tool==SH_MOSAIC) {
            if (m->brush) {
                if (!sh_mosaic_stroke(raster,s,m)) return 0;
            } else sh_mosaic_rect(raster,s,m);
            ++i;
        } else {
            unsigned start=i;
            while (i<end && s->marks[i].tool!=SH_MOSAIC) ++i;
            if (!vectors(context,s,start,i)) return 0;
        }
    }
    return 1;
}
