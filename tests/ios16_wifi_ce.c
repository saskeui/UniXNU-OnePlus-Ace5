#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "../ios16/wifi/giulia_wifi_ce.h"
struct fixture {struct gwc_state s;struct gwc_io io;uint32_t regs[0xa000/4];uint8_t ram[GWC_BYTES];unsigned reads,writes,received,deny,lose;};
static uint32_t readreg(void *v,uint32_t a){struct fixture *f=v;assert(a>=0x1b80000&&a<0x1b8a000&&!(a&3));f->reads++;return f->regs[(a-0x1b80000)/4];}
static void writereg(void *v,uint32_t a,uint32_t n){struct fixture *f=v;assert(a>=0x1b80000&&a<0x1b8a000&&!(a&3));f->writes++;if(a!=f->lose)f->regs[(a-0x1b80000)/4]=n;}
static int ready(void *v,uint64_t pa,size_t n){struct fixture *f=v;assert(pa==0x20000000&&n==GWC_BYTES);return !f->deny;}
static void syncmem(void *v,size_t off,size_t n,int to){(void)v;(void)to;assert(off<=GWC_BYTES&&n<=GWC_BYTES-off);}
static int receive(void *v,unsigned pipe,const void *p,size_t n){struct fixture *f=v;assert(pipe==1||pipe==2);assert((n==100||n==3520)&&gwq_u32(p)==f->received);f->received++;return 0;}
static struct fixture *make(void){struct fixture *f=calloc(1,sizeof(*f));assert(f);f->io=(struct gwc_io){f,readreg,writereg,ready,syncmem,receive,f->ram,0x20000000};return f;}
static void device_rx_len(struct fixture *f,unsigned index,unsigned sequence,unsigned len){
    struct gwc_ring *r=&f->s.ring[index],*st=&f->s.ring[index+1];
    unsigned consumer=gwq_u32(f->ram+r->remote)/2,producer=gwq_u32(f->ram+st->remote)/4;
    assert(consumer!=r->head);uint64_t pa=gwq_u64(f->ram+r->desc+consumer*8);
    assert(pa>=f->io.dma&&pa-f->io.dma<=GWC_BYTES-r->buf_size);
    gwq_w32(f->ram+(pa-f->io.dma),sequence);gwq_w32(f->ram+st->desc+producer*16,len<<16);
    gwq_w32(f->ram+r->remote,((consumer+1)&(r->count-1))*2);
    gwq_w32(f->ram+st->remote,((producer+1)&(st->count-1))*4);
}
static void device_rx(struct fixture *f,unsigned index,unsigned sequence){device_rx_len(f,index,sequence,100u);}
int main(void){
    struct fixture *f=make();assert(!gwc_init(&f->s,&f->io));
    /* CE1 uses 2048 B buffers; CE2/CE3 WMI pipes use Kiwi 3520 B buffers. */
    assert((f->regs[(0x1b830b0u-0x1b80000u)/4]&0xffffu)==GWC_BUFFER);
    assert((f->regs[(0x1b850b0u-0x1b80000u)/4]&0xffffu)==GWC_WMI_BUFFER);
    for(unsigned i=0;i<1400;i++){device_rx(f,i&1?1:3,i);assert(!gwc_poll(&f->s,&f->io));}assert(f->received==1400);
    /* Verify 3520 B WMI event on CE2 succeeds without GWC_LENGTH. */
    device_rx_len(f,3,1400,GWC_WMI_BUFFER);assert(!gwc_poll(&f->s,&f->io)&&f->received==1401);
    uint8_t msg[100]={0x01};
    for(unsigned i=0;i<31;i++){
        assert(!gwc_send(&f->s,&f->io,3,msg,sizeof(msg)));
        /* CE_SRC_DESC.meta_info must carry HTC endpoint ID (msg[0]=1), not r->head. */
        assert(gwq_u32(f->ram+f->s.ring[5].desc+i*16+8)==1u);
    }
    assert(gwc_send(&f->s,&f->io,3,msg,sizeof(msg))==GWC_FULL);
    struct gwc_ring *r=&f->s.ring[5];gwq_w32(f->ram+r->remote,r->head*4);
    /* Verify 3520 B WMI command on CE3 succeeds, while 3521 B is rejected. */
    uint8_t big_wmi[GWC_WMI_BUFFER+1]={1};
    assert(gwc_send(&f->s,&f->io,3,big_wmi,GWC_WMI_BUFFER+1)==GWC_ARGUMENT);
    assert(!gwc_send(&f->s,&f->io,3,big_wmi,GWC_WMI_BUFFER));
    gwq_w32(f->ram+r->remote,r->head*4);
    for(unsigned i=0;i<100;i++){assert(!gwc_send(&f->s,&f->io,3,msg,sizeof(msg)));gwq_w32(f->ram+r->remote,r->head*4);}
    uint8_t htt[257]={2};assert(gwc_send(&f->s,&f->io,4,htt,sizeof(htt))==GWC_ARGUMENT);
    for(unsigned i=0;i<255;i++)assert(!gwc_send(&f->s,&f->io,4,htt,256));
    assert(gwq_u32(f->ram+f->s.ring[6].desc+8)==2u);
    assert(gwc_send(&f->s,&f->io,4,htt,256)==GWC_FULL);
    r=&f->s.ring[6];gwq_w32(f->ram+r->remote,r->head*4);assert(!gwc_send(&f->s,&f->io,4,htt,256));
    assert(gwc_stop(&f->s,&f->io)&&!f->s.active);free(f);
    f=make();f->deny=1;assert(gwc_init(&f->s,&f->io)==GWC_DMA&&!f->writes);free(f);
    f=make();f->regs[0x10/4]=0x40;assert(gwc_init(&f->s,&f->io)==GWC_INHERITED&&!f->writes);free(f);
    f=make();f->lose=0x1b80010;assert(gwc_init(&f->s,&f->io)==GWC_REGISTER);assert(gwc_stop(&f->s,&f->io));free(f);
    f=make();assert(!gwc_init(&f->s,&f->io));gwq_w32(f->ram+f->s.ring[4].remote,3);assert(gwc_poll(&f->s,&f->io)==GWC_POINTER);free(f);
    /* CE1 rejects >2048 B; CE2 rejects >3520 B and populates fail diagnostics. */
    f=make();assert(!gwc_init(&f->s,&f->io));device_rx_len(f,1,0,GWC_BUFFER+1);
    assert(gwc_poll(&f->s,&f->io)==GWC_LENGTH&&!f->received&&f->s.fail_pipe==1&&f->s.fail_len==GWC_BUFFER+1);free(f);
    f=make();assert(!gwc_init(&f->s,&f->io));device_rx_len(f,3,0,GWC_WMI_BUFFER+1);
    assert(gwc_poll(&f->s,&f->io)==GWC_LENGTH&&!f->received&&f->s.fail_pipe==2&&f->s.fail_len==GWC_WMI_BUFFER+1);free(f);
    uint8_t pipes[180],svc[168];gwc_qmi_tables(pipes,svc);assert(gwq_u32(pipes+4)==2&&gwq_u32(pipes+24)==1);
    /* Kiwi target_ce_config: CE2/CE3 max_buf_size=3520 and CE5 nentries=0. */
    assert(gwq_u32(pipes+2*20+12)==GWC_WMI_BUFFER&&gwq_u32(pipes+3*20+12)==GWC_WMI_BUFFER);
    assert(gwq_u32(pipes+5*20+8)==0u);
    assert(gwq_u32(svc+4)==2&&gwq_u32(svc+16)==1&&gwq_u32(svc+11*12+8)==2);
    puts("Copy Engine model: 1,400 descriptor/buffer recycles, Kiwi 3520B WMI/CE5=0/meta_data, TX wrap/full, ownership and corruption checks passed");return 0;
}
