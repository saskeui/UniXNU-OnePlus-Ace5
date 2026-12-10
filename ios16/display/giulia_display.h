/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 native panel presentation. UIKit keeps its supported D22 layout; every
 * logical pixel rectangle is mapped over the complete 1264x2780 panel. The
 * inverse HID transform is normalized over that same complete panel.
 *
 * Kernel builds use -mgeneral-regs-only (FP_ARITH=0): streaming writes use pure
 * ARM64 GPR ldnp/stnp (64 bytes/iter; 5056 B stride is an exact 79x64 multiple)
 * and precomputed cached row/column LUTs for multi-threaded stripe presentation.
 */
#ifndef GIULIA_DISPLAY_H
#define GIULIA_DISPLAY_H
#include <stdint.h>
#include <stddef.h>
#define GD_WIDTH 1264u
#define GD_HEIGHT 2780u
#define GD_STRIDE 5056u
#define GD_CANVAS_W 1125u
#define GD_CANVAS_H 2436u
struct gd_rect { int32_t x,y,w,h; };
struct gd_plan {
    unsigned x0,x1,y0,y1;
    unsigned stride,src_x0,unscaled,valid;
    size_t row_bytes;
    const uint8_t *base;
    struct gd_rect cached_src,cached_dst;
    unsigned cached_valid;
    uint16_t columns[GD_WIDTH];
    uint16_t rows[GD_HEIGHT];
};
static inline unsigned gd_touch(int coordinate,unsigned extent) {
    if(coordinate<=0 || extent<2)return 0;
    if((unsigned)coordinate>=extent-1)return 65535;
    return (unsigned)((uint64_t)(unsigned)coordinate*65535/(extent-1));
}
static inline int64_t gd_ceil(int64_t value,unsigned mul,unsigned div) {
    return (value*mul+div-1)/div; /* called only with nonnegative values */
}
/* Non-temporal pure-GPR 64-byte streaming copy (FP_ARITH=0, Device-GRE/WC safe
 * when 16-byte aligned; aligned 32-bit tail never issues DC ZVA). */
static inline void gd_stream_copy(void *dst,const void *src,size_t len) {
#if defined(__aarch64__)
    if(len>=64u && ((((uintptr_t)dst)|((uintptr_t)src))&15u)==0u) {
        size_t n=len&~(size_t)63u;
        const uint8_t *s=(const uint8_t *)src;
        uint8_t *d=(uint8_t *)dst;
        while(n!=0u) {
            uint64_t r0,r1,r2,r3,r4,r5,r6,r7;
            __asm__ volatile(
                "ldnp %0, %1, [%8]\n\t"
                "ldnp %2, %3, [%8, #16]\n\t"
                "ldnp %4, %5, [%8, #32]\n\t"
                "ldnp %6, %7, [%8, #48]\n\t"
                "stnp %0, %1, [%9]\n\t"
                "stnp %2, %3, [%9, #16]\n\t"
                "stnp %4, %5, [%9, #32]\n\t"
                "stnp %6, %7, [%9, #48]"
                : "=&r"(r0),"=&r"(r1),"=&r"(r2),"=&r"(r3),
                  "=&r"(r4),"=&r"(r5),"=&r"(r6),"=&r"(r7)
                : "r"(s),"r"(d)
                : "memory");
            s+=64u;d+=64u;n-=64u;
        }
        size_t rem=len&63u;
        for(size_t i=0;i<rem;i+=4u)*(uint32_t *)(d+i)=*(const uint32_t *)(s+i);
        return;
    }
#endif
    __builtin_memcpy(dst,src,len);
}
static inline void gd_gather_row(uint32_t *line,const uint32_t *row,
    const uint16_t *columns,unsigned x0,unsigned x1) {
    unsigned x=x0;
    if((x&1u)==0u && (((uintptr_t)line)&7u)==0u) {
        uint64_t *line64=(uint64_t *)(line+x);
        unsigned pairs=(x1-x)>>1;
        unsigned i=0;
        for(;i+2u<=pairs;i+=2u,x+=4u) {
            uint64_t p0=row[columns[x]],p1=row[columns[x+1u]];
            uint64_t p2=row[columns[x+2u]],p3=row[columns[x+3u]];
            line64[i]=p0|(p1<<32);
            line64[i+1u]=p2|(p3<<32);
        }
        for(;i<pairs;i++,x+=2u) {
            uint64_t p0=row[columns[x]],p1=row[columns[x+1u]];
            line64[i]=p0|(p1<<32);
        }
    }
    for(;x<x1;x++)line[x]=row[columns[x]];
}
/* Validate bounds and build/reuse the row & column scaling plan. Returns 0 on
 * invalid geometry, 1 on valid (possibly empty-clipped; check plan->valid). */
static inline int gd_present_prepare(struct gd_plan *plan,void *panel,size_t panel_bytes,
    const void *source,size_t source_bytes,size_t offset,unsigned width,unsigned height,
    unsigned stride,struct gd_rect src,struct gd_rect dst) {
    if(!plan)return 0;
    plan->valid=0;
    if(!panel || !source || ((uintptr_t)panel&3) || ((uintptr_t)source&3) || (offset&3) || (stride&3) ||
        panel_bytes<(size_t)GD_STRIDE*GD_HEIGHT || !width || !height || width>16384 || height>16384 ||
        stride<(uint64_t)width*4 || src.x<0 || src.y<0 || src.w<=0 || src.h<=0 || dst.w<=0 || dst.h<=0 ||
        (uint64_t)src.x+(uint64_t)src.w>width || (uint64_t)src.y+(uint64_t)src.h>height || offset>source_bytes)return 0;
    uint64_t last=(uint64_t)(src.y+src.h-1)*stride+(uint64_t)(src.x+src.w)*4;
    if(last>source_bytes-offset)return 0;
    int64_t left=dst.x<0?0:dst.x,top=dst.y<0?0:dst.y;
    int64_t right=(int64_t)dst.x+dst.w,bottom=(int64_t)dst.y+dst.h;
    if(right>GD_CANVAS_W)right=GD_CANVAS_W;
    if(bottom>GD_CANVAS_H)bottom=GD_CANVAS_H;
    if(left>=right || top>=bottom)return 1;
    unsigned x0=(unsigned)gd_ceil(left,GD_WIDTH,GD_CANVAS_W),x1=(unsigned)gd_ceil(right,GD_WIDTH,GD_CANVAS_W);
    unsigned y0=(unsigned)gd_ceil(top,GD_HEIGHT,GD_CANVAS_H),y1=(unsigned)gd_ceil(bottom,GD_HEIGHT,GD_CANVAS_H);
    if(x0>=x1 || y0>=y1)return 1;
    unsigned hit=plan->cached_valid &&
        plan->cached_src.x==src.x && plan->cached_src.y==src.y &&
        plan->cached_src.w==src.w && plan->cached_src.h==src.h &&
        plan->cached_dst.x==dst.x && plan->cached_dst.y==dst.y &&
        plan->cached_dst.w==dst.w && plan->cached_dst.h==dst.h;
    if(!hit) {
        unsigned unscaled=1u;
        unsigned sx0=0u;
        for(unsigned x=x0;x<x1;x++) {
            int64_t logical=(int64_t)((uint64_t)x*GD_CANVAS_W/GD_WIDTH);
            unsigned sx=(unsigned)(src.x+(logical-dst.x)*src.w/dst.w);
            plan->columns[x]=(uint16_t)sx;
            if(x==x0)sx0=sx;
            else if(sx!=sx0+(x-x0))unscaled=0u;
        }
        for(unsigned y=y0;y<y1;y++) {
            int64_t logical=(int64_t)((uint64_t)y*GD_CANVAS_H/GD_HEIGHT);
            plan->rows[y]=(uint16_t)(src.y+(logical-dst.y)*src.h/dst.h);
        }
        plan->x0=x0;plan->x1=x1;plan->y0=y0;plan->y1=y1;
        plan->row_bytes=(size_t)(x1-x0)*4u;
        plan->src_x0=sx0;
        plan->unscaled=unscaled;
        plan->cached_src=src;
        plan->cached_dst=dst;
        plan->cached_valid=1u;
    }
    plan->stride=stride;
    plan->base=(const uint8_t *)source+offset;
    plan->valid=1u;
    return 1;
}
/* Render horizontal panel stripe [ys, ye) using a caller-owned GD_WIDTH line buffer. */
static inline void gd_present_stripe(const struct gd_plan *plan,void *panel,
    unsigned ys,unsigned ye,uint32_t *line) {
    if(!plan || !plan->valid || !panel)return;
    if(ys<plan->y0)ys=plan->y0;
    if(ye>plan->y1)ye=plan->y1;
    if(ys>=ye)return;
    unsigned x0=plan->x0,x1=plan->x1;
    size_t row_bytes=plan->row_bytes;
    if(plan->unscaled) {
        for(unsigned y=ys;y<ye;y++) {
            const uint32_t *row=(const uint32_t *)(plan->base+(uint64_t)plan->rows[y]*plan->stride);
            uint32_t *out=(uint32_t *)((uint8_t *)panel+(size_t)y*GD_STRIDE);
            gd_stream_copy(out+x0,row+plan->src_x0,row_bytes);
        }
        return;
    }
    if(!line)return;
    unsigned prev_sy=~0u;
    for(unsigned y=ys;y<ye;y++) {
        unsigned sy=plan->rows[y];
        if(sy!=prev_sy) {
            const uint32_t *row=(const uint32_t *)(plan->base+(uint64_t)sy*plan->stride);
            gd_gather_row(line,row,plan->columns,x0,x1);
            prev_sy=sy;
        }
        uint32_t *out=(uint32_t *)((uint8_t *)panel+(size_t)y*GD_STRIDE);
        gd_stream_copy(out+x0,line+x0,row_bytes);
    }
}
/* BGRA/32-bit pixels, no rotation. Bounds are checked before the first write.
 * A source rectangle may be scaled independently of the display transform.
 * Negative destination origins are clipped without shifting source content.
 * Out-of-range source rectangles are rejected rather than reading padding.
 */
static inline int gd_present(void *panel,size_t panel_bytes,const void *source,
    size_t source_bytes,size_t offset,unsigned width,unsigned height,unsigned stride,
    struct gd_rect src,struct gd_rect dst) {
    if(!panel || !source || ((uintptr_t)panel&3) || ((uintptr_t)source&3) || (offset&3) || (stride&3) ||
        panel_bytes<(size_t)GD_STRIDE*GD_HEIGHT || !width || !height || width>16384 || height>16384 ||
        stride<(uint64_t)width*4 || src.x<0 || src.y<0 || src.w<=0 || src.h<=0 || dst.w<=0 || dst.h<=0 ||
        (uint64_t)src.x+(uint64_t)src.w>width || (uint64_t)src.y+(uint64_t)src.h>height || offset>source_bytes)return 0;
    uint64_t last=(uint64_t)(src.y+src.h-1)*stride+(uint64_t)(src.x+src.w)*4;
    if(last>source_bytes-offset)return 0;
    int64_t left=dst.x<0?0:dst.x,top=dst.y<0?0:dst.y;
    int64_t right=(int64_t)dst.x+dst.w,bottom=(int64_t)dst.y+dst.h;
    if(right>GD_CANVAS_W)right=GD_CANVAS_W;
    if(bottom>GD_CANVAS_H)bottom=GD_CANVAS_H;
    if(left>=right || top>=bottom)return 1;
    unsigned x0=(unsigned)gd_ceil(left,GD_WIDTH,GD_CANVAS_W),x1=(unsigned)gd_ceil(right,GD_WIDTH,GD_CANVAS_W);
    unsigned y0=(unsigned)gd_ceil(top,GD_HEIGHT,GD_CANVAS_H),y1=(unsigned)gd_ceil(bottom,GD_HEIGHT,GD_CANVAS_H);
    if(x0>=x1 || y0>=y1)return 1;
    uint16_t columns[GD_WIDTH];
    unsigned unscaled=1u,sx0=0u;
    for(unsigned x=x0;x<x1;x++) {
        int64_t logical=(int64_t)((uint64_t)x*GD_CANVAS_W/GD_WIDTH);
        unsigned sx=(unsigned)(src.x+(logical-dst.x)*src.w/dst.w);
        columns[x]=(uint16_t)sx;
        if(x==x0)sx0=sx;
        else if(sx!=sx0+(x-x0))unscaled=0u;
    }
    const uint8_t *base=(const uint8_t *)source+offset;
    size_t row_bytes=(size_t)(x1-x0)*4u;
    if(unscaled) {
        for(unsigned y=y0;y<y1;y++) {
            int64_t logical=(int64_t)((uint64_t)y*GD_CANVAS_H/GD_HEIGHT);
            unsigned sy=(unsigned)(src.y+(logical-dst.y)*src.h/dst.h);
            const uint32_t *row=(const uint32_t *)(base+(uint64_t)sy*stride);
            uint32_t *out=(uint32_t *)((uint8_t *)panel+(size_t)y*GD_STRIDE);
            gd_stream_copy(out+x0,row+sx0,row_bytes);
        }
        return 1;
    }
    uint32_t line[GD_WIDTH];
    unsigned prev_sy=~0u;
    for(unsigned y=y0;y<y1;y++) {
        int64_t logical=(int64_t)((uint64_t)y*GD_CANVAS_H/GD_HEIGHT);
        unsigned sy=(unsigned)(src.y+(logical-dst.y)*src.h/dst.h);
        if(sy!=prev_sy) {
            const uint32_t *row=(const uint32_t *)(base+(uint64_t)sy*stride);
            gd_gather_row(line,row,columns,x0,x1);
            prev_sy=sy;
        }
        uint32_t *out=(uint32_t *)((uint8_t *)panel+(size_t)y*GD_STRIDE);
        gd_stream_copy(out+x0,line+x0,row_bytes);
    }
    return 1;
}
#endif
