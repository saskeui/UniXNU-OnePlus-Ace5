#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "../ios16/wifi/giulia_wifi_ce.h"
struct trace_ev { unsigned op,a,b,c,d; };
struct fixture {
    struct gwc_state s;struct gwc_io io;uint32_t regs[0xa000/4];uint8_t ram[GWC_BYTES];
    unsigned reads,writes,received,deny,lose,check_seq,trace_n;
    struct trace_ev traces[32];
};
static uint32_t readreg(void *v,uint32_t a){struct fixture *f=v;assert(a>=0x1b80000&&a<0x1b8a000&&!(a&3));f->reads++;return f->regs[(a-0x1b80000)/4];}
static void writereg(void *v,uint32_t a,uint32_t n){struct fixture *f=v;assert(a>=0x1b80000&&a<0x1b8a000&&!(a&3));f->writes++;if(a!=f->lose)f->regs[(a-0x1b80000)/4]=n;}
static int ready(void *v,uint64_t pa,size_t n){struct fixture *f=v;assert(pa==0x20000000&&n==GWC_BYTES);return !f->deny;}
static void syncmem(void *v,size_t off,size_t n,int to){(void)v;(void)to;assert(off<=GWC_BYTES&&n<=GWC_BYTES-off);}
static int receive(void *v,unsigned pipe,const void *p,size_t n){
    struct fixture *f=v;assert(pipe==1||pipe==2);
    if(f->check_seq)assert(n==100||n==388||n==391);
    else assert((n==100||n==3520)&&gwq_u32(p)==f->received);
    f->received++;return 0;
}
static void trace_cb(void *v,unsigned op,unsigned a,unsigned b,unsigned c,unsigned d){
    struct fixture *f=v;
    assert(f->trace_n<32u);
    f->traces[f->trace_n++]=(struct trace_ev){op,a,b,c,d};
}
static struct fixture *make(void){struct fixture *f=calloc(1,sizeof(*f));assert(f);f->io=(struct gwc_io){f,readreg,writereg,ready,syncmem,receive,f->ram,0x20000000,NULL};return f;}
static void device_rx_pkt(struct fixture *f,unsigned index,unsigned len,const void *hdr,size_t hlen){
    struct gwc_ring *r=&f->s.ring[index],*st=&f->s.ring[index+1];
    unsigned consumer=gwq_u32(f->ram+r->remote)/2,producer=gwq_u32(f->ram+st->remote)/4;
    assert(consumer!=r->head);uint64_t pa=gwq_u64(f->ram+r->desc+consumer*8);
    assert(pa>=f->io.dma&&pa-f->io.dma<=GWC_BYTES-r->buf_size);
    assert(hlen<=len&&hlen<=r->buf_size);
    size_t zero_n=len<=r->buf_size?len:r->buf_size;
    memset(f->ram+(pa-f->io.dma),0,zero_n);
    if(hdr&&hlen)memcpy(f->ram+(pa-f->io.dma),hdr,hlen);
    gwq_w32(f->ram+st->desc+producer*16,len<<16);
    gwq_w32(f->ram+r->remote,((consumer+1)&(r->count-1))*2);
    gwq_w32(f->ram+st->remote,((producer+1)&(st->count-1))*4);
}
static void device_rx_len(struct fixture *f,unsigned index,unsigned sequence,unsigned len){
    uint8_t seq[4];gwq_w32(seq,sequence);device_rx_pkt(f,index,len,seq,sizeof(seq));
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
    /* Multi-packet CE1+CE2 gwc_poll (including len=388 and len=391 WMI 0x7001)
     * with trace callback enabled fires exact sub-step ordering. */
    f=make();f->check_seq=1;f->io.trace=trace_cb;assert(!gwc_init(&f->s,&f->io));
    uint8_t htc_ctrl[12]={0,0,8,0,0,0,0,0,1,0,0,0};
    uint8_t wmi_7001[12]={1,0,0,0,0,0,0,0,0x01,0x70,0,0};
    device_rx_pkt(f,1,100u,htc_ctrl,sizeof(htc_ctrl));
    device_rx_pkt(f,3,388u,wmi_7001,sizeof(wmi_7001));
    device_rx_pkt(f,3,391u,wmi_7001,sizeof(wmi_7001));
    assert(!gwc_poll(&f->s,&f->io)&&f->received==3&&f->trace_n==20u);
    assert(f->traces[0].op==GWC_TRACE_READ_HP&&f->traces[0].a==1&&f->traces[0].b==0&&f->traces[0].c==1);
    assert(f->traces[1].op==GWC_TRACE_RX_DESC&&f->traces[1].a==1&&f->traces[1].d==100u);
    assert(f->traces[2].op==GWC_TRACE_CB_ENTER&&f->traces[2].a==1&&f->traces[2].b==0&&f->traces[2].c==1&&f->traces[2].d==100u);
    assert(f->traces[3].op==GWC_TRACE_CB_DONE&&f->traces[3].a==1&&f->traces[3].b==0);
    assert(f->traces[4].op==GWC_TRACE_WRITE_TP&&f->traces[4].a==1&&f->traces[4].b==0x1b8340cu&&f->traces[4].c==4u);
    assert(f->traces[5].op==GWC_TRACE_REFILL&&f->traces[5].a==1&&f->traces[5].d==0x1b83400u);
    assert(f->traces[6].op==GWC_TRACE_WRITE_HP&&f->traces[6].a==1&&f->traces[6].b==0x1b83400u&&f->traces[6].c==0u);
    assert(f->traces[7].op==GWC_TRACE_READ_HP&&f->traces[7].a==2&&f->traces[7].b==0&&f->traces[7].c==2);
    assert(f->traces[8].op==GWC_TRACE_RX_DESC&&f->traces[8].a==2&&f->traces[8].d==388u);
    assert(f->traces[9].op==GWC_TRACE_CB_ENTER&&f->traces[9].a==2&&f->traces[9].b==1&&f->traces[9].c==0x7001u&&f->traces[9].d==388u);
    assert(f->traces[10].op==GWC_TRACE_CB_DONE&&f->traces[10].a==2&&f->traces[10].b==0);
    assert(f->traces[11].op==GWC_TRACE_WRITE_TP&&f->traces[11].a==2&&f->traces[11].b==0x1b8540cu&&f->traces[11].c==4u);
    assert(f->traces[12].op==GWC_TRACE_REFILL&&f->traces[12].a==2&&f->traces[12].d==0x1b85400u);
    assert(f->traces[13].op==GWC_TRACE_WRITE_HP&&f->traces[13].a==2&&f->traces[13].b==0x1b85400u&&f->traces[13].c==0u);
    assert(f->traces[14].op==GWC_TRACE_RX_DESC&&f->traces[14].a==2&&f->traces[14].d==391u);
    assert(f->traces[15].op==GWC_TRACE_CB_ENTER&&f->traces[15].a==2&&f->traces[15].b==1&&f->traces[15].c==0x7001u&&f->traces[15].d==391u);
    assert(f->traces[16].op==GWC_TRACE_CB_DONE&&f->traces[16].a==2&&f->traces[16].b==0);
    assert(f->traces[17].op==GWC_TRACE_WRITE_TP&&f->traces[17].a==2&&f->traces[17].b==0x1b8540cu&&f->traces[17].c==8u);
    assert(f->traces[18].op==GWC_TRACE_REFILL&&f->traces[18].a==2&&f->traces[18].d==0x1b85400u);
    assert(f->traces[19].op==GWC_TRACE_WRITE_HP&&f->traces[19].a==2&&f->traces[19].b==0x1b85400u&&f->traces[19].c==2u);
    free(f);
    puts("Copy Engine model: 1,400 descriptor/buffer recycles, Kiwi 3520B WMI/CE5=0/meta_data, multi-packet trace order, TX wrap/full, ownership and corruption checks passed");return 0;
}
