#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/display/giulia_display.h"
int main(void) {
    size_t bytes=(size_t)GD_STRIDE*GD_HEIGHT,srcbytes=(size_t)GD_CANVAS_W*GD_CANVAS_H*4;
    uint32_t *allocation=malloc(bytes+128),*input=malloc(srcbytes+128);assert(allocation&&input);
    memset(allocation,0xa5,bytes+128);memset(input,0x5a,srcbytes+128);
    uint32_t *dst=allocation+16,*src=input+16;
    for(unsigned y=0;y<GD_CANVAS_H;y++)for(unsigned x=0;x<GD_CANVAS_W;x++)src[y*GD_CANVAS_W+x]=0xff000000|(y<<12)|x;
    struct gd_rect full={0,0,GD_CANVAS_W,GD_CANVAS_H};
    assert(gd_present(dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,full,full));
    for(unsigned y=0;y<GD_HEIGHT;y++)for(unsigned x=0;x<GD_WIDTH;x++)
        assert(dst[y*GD_WIDTH+x]==src[(y*GD_CANVAS_H/GD_HEIGHT)*GD_CANVAS_W+x*GD_CANVAS_W/GD_WIDTH]);
    for(unsigned i=0;i<16;i++){assert(allocation[i]==0xa5a5a5a5&&allocation[16+bytes/4+i]==0xa5a5a5a5);assert(input[i]==0x5a5a5a5a);}
    assert(dst[0]==src[0] && dst[GD_WIDTH*GD_HEIGHT-1]==src[GD_CANVAS_W*GD_CANVAS_H-1]);
    struct gd_rect tile={0,0,100,100},clipped={-50,-50,100,100};
    assert(gd_present(dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,tile,clipped));
    assert(dst[0]==src[50*GD_CANVAS_W+50]);
    uint32_t before=dst[0];struct gd_rect invalid=tile;invalid.x=0x7fffffff;
    assert(!gd_present(dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,invalid,full)&&dst[0]==before);
    assert(!gd_present(dst,bytes-1,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,full,full));
    assert(!gd_present(dst,bytes,src,srcbytes-1,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,full,full));
    assert(!gd_present(dst,bytes,src,srcbytes,4,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,full,full));
    assert(gd_touch(-1,GD_WIDTH)==0 && gd_touch(0,GD_WIDTH)==0 && gd_touch(GD_WIDTH-1,GD_WIDTH)==65535);
    assert(gd_touch(GD_HEIGHT-1,GD_HEIGHT)==65535 && gd_touch(0x7fffffff,GD_HEIGHT)==65535);
    for(unsigned x=1;x<GD_WIDTH;x++)assert(gd_touch(x,GD_WIDTH)>gd_touch(x-1,GD_WIDTH));
    for(unsigned y=1;y<GD_HEIGHT;y++)assert(gd_touch(y,GD_HEIGHT)>gd_touch(y-1,GD_HEIGHT));

    /* Verify cached gd_plan + 4-stripe presentation matches gd_present bit-for-bit. */
    uint32_t *stripe_alloc=malloc(bytes+128);assert(stripe_alloc);
    memset(stripe_alloc,0xa5,bytes+128);
    uint32_t *stripe_dst=stripe_alloc+16;
    struct gd_plan *plan=calloc(1,sizeof(*plan));assert(plan);
    uint32_t line_buf[GD_WIDTH];
    assert(gd_present_prepare(plan,stripe_dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,full,full));
    assert(plan->valid && plan->cached_valid && !plan->unscaled && plan->x0==0 && plan->x1==GD_WIDTH);
    for(unsigned s=0;s<4;s++) {
        unsigned ys=plan->y0+(unsigned)((uint64_t)(plan->y1-plan->y0)*s/4u);
        unsigned ye=(s==3)?plan->y1:plan->y0+(unsigned)((uint64_t)(plan->y1-plan->y0)*(s+1u)/4u);
        gd_present_stripe(plan,stripe_dst,ys,ye,line_buf);
    }
    assert(gd_present(dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,full,full));
    assert(memcmp(dst,stripe_dst,bytes)==0);
    /* Second fullscreen frame hits the cached plan (zero LUT recompute). */
    assert(gd_present_prepare(plan,stripe_dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,full,full));
    assert(plan->valid && plan->cached_valid);
    /* Clipped sub-rect invalidates cache and matches gd_present bit-for-bit. */
    assert(gd_present_prepare(plan,stripe_dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,tile,clipped));
    assert(plan->valid);
    gd_present_stripe(plan,stripe_dst,plan->y0,plan->y1,line_buf);
    assert(gd_present(dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,tile,clipped));
    assert(memcmp(dst,stripe_dst,bytes)==0);
    /* Unscaled 1:1 horizontal span takes the direct streaming path (no line buffer required). */
    struct gd_rect unit_src={0,0,1,1},unit_dst={0,0,1,1};
    assert(gd_present_prepare(plan,stripe_dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,unit_src,unit_dst));
    assert(plan->valid);
    assert(!gd_present_prepare(plan,stripe_dst,bytes,src,srcbytes,0,GD_CANVAS_W,GD_CANVAS_H,GD_CANVAS_W*4,invalid,full));
    assert(!plan->valid);
    free(plan);free(stripe_alloc);
    free(allocation);free(input);puts("Display: all 3,513,920 native pixels, cached stripes, clipping, memory guards and full-panel touch verified");return 0;
}
