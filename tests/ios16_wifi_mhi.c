/* An endpoint model reads the actual DMA descriptors and complete image. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ios16/wifi/giulia_wifi_mhi.h"
static struct {
    uint32_t reg[4096/4];
    unsigned ready,master,verified,writes,enable_fail,disable_fail,bhi_fail,bhie_fail;
    unsigned bhi_timeout,bhie_timeout,ready_timeout,m0_timeout,sbl_timeout,amss_timeout;
    unsigned bad_chdb,bar_dead;
    unsigned producer[2],command_fail,command_timeout,received,rx_head,tx_noauto;
    unsigned long long delays;
    unsigned state_logs,last_state_ring,last_state_code,last_state_writes_before,last_state_status,m0_seen;
    unsigned char *arena,*image;size_t image_bytes;
} h;
static void state_log(void *p,unsigned ring,unsigned code,uint32_t status) {
    (void)p;h.state_logs++;h.last_state_ring=ring;h.last_state_code=code;
    h.last_state_writes_before=h.writes;h.last_state_status=status;
}
static struct gwm_io io;
static uint32_t read_reg(void *p,uint32_t reg) {(void)p;assert(reg<4096);return h.bar_dead?0xffffffffu:h.reg[reg/4];}
static uint64_t mmio64(unsigned reg) {return h.reg[reg/4]|((uint64_t)h.reg[reg/4+1]<<32);}
static unsigned char *from_dma(uint64_t addr,size_t n) {
    assert(addr>=io.dma_base && n<=io.dma_bytes && addr-io.dma_base<=io.dma_bytes-n);
    return h.arena+(size_t)(addr-io.dma_base);
}
static void post_event(unsigned ring,unsigned type,unsigned channel,unsigned code,uint64_t pointer,unsigned length) {
    unsigned count=ring?256:32,base=ring?GWM_DATA:GWM_CONTROL;
    unsigned char *e=h.arena+base+h.producer[ring]*16;
    gwm_put64(e,pointer);gwm_put32(e+8,(code<<24)|length);gwm_put32(e+12,(channel<<24)|(type<<16));
    h.producer[ring]=(h.producer[ring]+1)%count;
    gwm_put64(h.arena+GWM_ECA+ring*44+28,io.dma_base+base+h.producer[ring]*16);
}
static void write_reg(void *p,uint32_t reg,uint32_t value) {
    (void)p;assert(reg<4096);h.writes++;h.reg[reg/4]=value;
    if(reg==0x218) {
        assert(h.master && h.verified && h.ready && value && !(value&0xc0000000u));
        size_t n=h.reg[0x210/4];assert(n==GWM_SEGMENT);
        assert(!memcmp(from_dma(mmio64(0x208),n),h.image,n));
        h.reg[0x22c/4]=h.bhi_timeout?0:(h.bhi_fail?0xc0000000u:0x80000000u);
        h.reg[0x48/4]=h.ready_timeout?0:1;
        h.reg[0x228/4]=h.sbl_timeout?0:1;
    }
    if(reg==0x38 && !(value&2) && (value&0xff00)==0x200) {
        assert(h.master && h.reg[0x22c/4]==0x80000000u);
        if(!h.m0_seen) {
            h.m0_seen=1;
            assert(mmio64(0x58)==io.dma_base && mmio64(0x60)==io.dma_base+GWM_ECA);
            assert(mmio64(0x68)==io.dma_base+GWM_CRC);
            assert(mmio64(0x80)==io.dma_base && mmio64(0x88)==io.dma_base+io.dma_bytes-1);
            unsigned char *event=from_dma(mmio64(0x60),88);
            assert(gwm_u32(event+4)==1 && gwm_u64(event+20)==32*16);
            assert(gwm_u64(event+36)==io.dma_base+GWM_CONTROL+31*16);
            assert(gwm_u64(event+44+36)==io.dma_base+GWM_DATA+255*16);
        }
        h.reg[0x48/4]=h.m0_timeout?1:0x201;
    }
    if(reg==0x43c) {
        assert(h.master && h.reg[0x228/4]==1 && (h.reg[0x48/4]&0xff00)==0x200);
        unsigned n=h.reg[0x434/4];assert(n==3*16);
        unsigned char *vectors=from_dma(mmio64(0x42c),n);
        size_t copied=0;
        for(unsigned i=0;i<n/16;i++) {
            uint64_t addr=gwm_u64(vectors+i*16),bytes=gwm_u64(vectors+i*16+8);
            assert(bytes>0 && bytes<=GWM_SEGMENT && copied+bytes<=h.image_bytes);
            assert(!memcmp(from_dma(addr,(size_t)bytes),h.image+copied,(size_t)bytes));
            copied+=(size_t)bytes;
        }
        assert(copied==h.image_bytes);
        h.reg[0x444/4]=h.bhie_timeout?0:(h.bhie_fail?0xc0000000u:0x80000000u)|value;
        h.reg[0x228/4]=h.amss_timeout?1:2;
    }
    if(reg==0x70 && !h.command_timeout) {
        uint64_t wp=mmio64(0x70),base=io.dma_base+GWM_COMMAND;
        assert(wp>=base && wp<base+128*16 && !((wp-base)&15));
        unsigned slot=((unsigned)((wp-base)/16)+127)%128;
        unsigned char *cmd=h.arena+GWM_COMMAND+slot*16;
        uint32_t command=gwm_u32(cmd+12);unsigned channel=command>>24;
        assert((channel==20 || channel==21) && ((command>>16)&255)==18);
        assert(gwm_u32(h.arena+channel*44)==1);
        post_event(0,0x21,0,h.command_fail?0x11:1,base+slot*16,0);
    }
    if(reg==0x800+20*8 && !h.tx_noauto) {
        uint64_t wp=mmio64(reg),base=io.dma_base+GWM_TX_RING;
        assert(wp>=base && wp<base+64*16 && !((wp-base)&15));
        unsigned slot=((unsigned)((wp-base)/16)+63)%64;
        unsigned char *tre=h.arena+GWM_TX_RING+slot*16;
        unsigned length=gwm_u32(tre+8);assert(length && length<=GWM_PACKET);
        assert(from_dma(gwm_u64(tre),length)>=h.arena+GWM_TX_DATA);
        post_event(1,0x22,20,2,base+slot*16,length);
    }
}
static void delay(void *p,unsigned us) {(void)p;assert(us==1000);h.delays+=us;assert(h.delays<=30000000);}
static int dma_ready(void *p,uint64_t addr,size_t bytes) {(void)p;assert(addr==io.dma_base && bytes==io.dma_bytes);return h.ready;}
static int master(void *p,int on) {(void)p;if(on) {h.master=1;return !h.enable_fail;} if(h.disable_fail)return 0;h.master=0;return 1;}
static int verify(void *p,const void *bytes,size_t n,unsigned major) {(void)p;assert(major==2);return h.verified && n==h.image_bytes && bytes==h.image;}
static void sync_dma(void *p,size_t off,size_t n,int to_device) {(void)p;(void)to_device;assert(off<=io.dma_bytes && n<=io.dma_bytes-off);}
static void receive(void *p,const void *data,size_t n) {
    (void)p;assert(n==4 && gwm_u32(data)==h.received);h.received++;
}
static void inject_rx(void) {
    uint64_t ptr=gwm_u64(h.arena+GWM_RX_RING+h.rx_head*16);
    unsigned char *data=from_dma(ptr,4);gwm_put32(data,h.received);
    post_event(1,0x22,21,2,io.dma_base+GWM_RX_RING+h.rx_head*16,4);
    h.rx_head=(h.rx_head+1)%64;
}
static void init(void) {
    unsigned char *arena=h.arena,*image=h.image;
    memset(&h,0,sizeof(h));h.arena=arena;h.image=image;h.image_bytes=GWM_SEGMENT*2+31;
    h.ready=h.verified=1;
    h.reg[0x224/4]=0x12000201;h.reg[0x28/4]=0x200;h.reg[0x2c/4]=0x400;
    h.reg[0x18/4]=0x800;h.reg[0x20/4]=0xc00;h.reg[0x10/4]=128;
    io=(struct gwm_io){0,read_reg,write_reg,delay,dma_ready,master,verify,sync_dma,receive,
                       h.arena,0x98000000,0x1400000,4096,state_log};
}
static int run(struct gwm_state *s) {gwm_zero(s,sizeof(*s));return gwm_boot(&io,s,h.image,h.image_bytes,0x3fffffff);}
int main(void) {
    struct gwm_state s;unsigned cases=0;
    h.arena=malloc(0x1400000);h.image=malloc(GWM_SEGMENT*2+31);assert(h.arena&&h.image);
    for(size_t i=0;i<GWM_SEGMENT*2+31;i++) h.image[i]=(unsigned char)(i*37+11);
    init();assert(run(&s)==GWM_OK && s.stage==GWM_MISSION && s.ee==2 && h.master);
    assert(s.sequence==1 && s.rddm_armed==1);
    assert(mmio64(0x460)==io.dma_base+GWM_RDDM_VECTOR && h.reg[0x468/4]==15*16u && (h.reg[0x470/4]&0x3fffffffu)==2u);
    assert(gwm_stop(&io,&s) && !h.master);cases++;
    init();h.ready=0;assert(run(&s)==GWM_DMA_NOT_READY && !h.writes && !h.master);cases++;
    init();h.verified=0;assert(run(&s)==GWM_IMAGE_REJECTED && !h.writes);cases++;
    init();h.reg[0x228/4]=2;assert(run(&s)==GWM_INHERITED && !h.writes);cases++;
    init();h.reg[0x28/4]=0xfffffff0;assert(run(&s)==GWM_REGISTER && !h.writes);cases++;
    init();h.reg[0x2c/4]=0x3f0;assert(run(&s)!=GWM_OK && !h.master);cases++;
    init();h.enable_fail=1;assert(run(&s)==GWM_DMA_NOT_READY && !h.master);cases++;
    init();h.bhi_fail=1;assert(run(&s)==GWM_BHI_ERROR && !h.master);cases++;
    init();h.bhi_timeout=1;assert(run(&s)==GWM_BHI_TIMEOUT && !h.master && h.delays==10000000);cases++;
    init();h.ready_timeout=1;assert(run(&s)==GWM_READY_TIMEOUT && !h.master);cases++;
    init();h.m0_timeout=1;assert(run(&s)==GWM_STATE_TIMEOUT && !h.master);cases++;
    init();h.sbl_timeout=1;assert(run(&s)==GWM_STATE_TIMEOUT && !h.master);cases++;
    init();h.bhie_fail=1;assert(run(&s)==GWM_BHIE_ERROR && !h.master);cases++;
    init();h.bhie_timeout=1;assert(run(&s)==GWM_BHIE_TIMEOUT && !h.master);cases++;
    init();h.amss_timeout=1;assert(run(&s)==GWM_STATE_TIMEOUT && !h.master);cases++;
    init();h.reg[0x18/4]=0xfff;assert(run(&s)==GWM_REGISTER && !h.master);cases++;
    init();h.bar_dead=1;assert(run(&s)==GWM_REGISTER && !h.writes);cases++;
    init();h.bhi_fail=1;h.disable_fail=1;
    assert(run(&s)==GWM_BHI_ERROR && s.quarantined && h.master);cases++;
    init();io.dma_base=0xffffffffffull;assert(run(&s)==GWM_ARGUMENT && !h.writes);cases++;
    init();assert(run(&s)==GWM_OK);unsigned writes=h.writes;
    assert(gwm_boot(&io,&s,h.image,h.image_bytes,1)==GWM_INHERITED && h.writes==writes && s.bus_master);cases++;
    assert(gwm_start_channels(&io,&s)==GWM_OK && s.running && s.rx_wp==63);cases++;
    for(unsigned i=0;i<300;i++) {inject_rx();assert(gwm_poll(&io,&s,32)==GWM_OK);}
    assert(h.received==300 && s.rx_rp==h.rx_head);cases++;
    uint32_t packet=0x12345678;
    for(unsigned i=0;i<140;i++) {assert(gwm_send(&io,&s,&packet,sizeof(packet))==GWM_OK);assert(gwm_poll(&io,&s,32)==GWM_OK);}
    assert(s.tx_wp==s.tx_rp);cases++;
    h.tx_noauto=1;
    for(unsigned i=0;i<63;i++) assert(gwm_send(&io,&s,&packet,4)==GWM_OK);
    assert(gwm_send(&io,&s,&packet,4)==GWM_RING_FULL);cases++;
    post_event(1,0x22,20,2,io.dma_base+GWM_TX_RING+((s.tx_wp+63)&63)*16,4);
    assert(gwm_poll(&io,&s,32)==GWM_OK && s.tx_rp==s.tx_wp);cases++;
    post_event(1,0x22,21,2,io.dma_base+GWM_COMMAND,4);
    assert(gwm_poll(&io,&s,32)==GWM_EVENT_CORRUPT && !h.master);cases++;
    init();assert(run(&s)==GWM_OK);h.command_fail=1;
    assert(gwm_start_channels(&io,&s)==GWM_COMMAND_ERROR && !h.master);cases++;
    init();assert(run(&s)==GWM_OK);h.command_timeout=1;
    assert(gwm_start_channels(&io,&s)==GWM_COMMAND_TIMEOUT && !h.master);cases++;
    init();assert(run(&s)==GWM_OK && gwm_start_channels(&io,&s)==GWM_OK);
    gwm_put64(h.arena+GWM_ECA+44+28,io.dma_base+io.dma_bytes);
    assert(gwm_poll(&io,&s,32)==GWM_EVENT_CORRUPT && !h.master);cases++;
    init();assert(run(&s)==GWM_OK && gwm_start_channels(&io,&s)==GWM_OK);
    h.reg[0x48/4]=0x205;h.reg[0x228/4]=3;h.reg[0x230/4]=0xdeadbeefu;
    h.reg[0x234/4]=0x11110001u;h.reg[0x238/4]=0x22220002u;h.reg[0x23c/4]=0x33330003u;
    h.reg[0x478/4]=0x80000002u;
    memcpy(h.arena+GWM_RDDM_DATA+0x1200,"Asserted in:0x18b4f24:0x18b6514, line#7055\n",44);
    assert(gwm_poll(&io,&s,32)==GWM_REGISTER && !h.master);
    assert(s.mhi_status==0x205 && s.bhi_ee==3 && s.bhi_errcode==0xdeadbeefu);
    assert(s.bhi_errdbg[0]==0x11110001u && s.bhi_errdbg[1]==0x22220002u && s.bhi_errdbg[2]==0x33330003u);
    assert(s.rddm_status==0x80000002u && !strcmp(s.rddm_sfr,"Asserted in:0x18b4f24:0x18b6514, line#7055"));
    assert(s.rddm_elf_phnum==0 && s.rddm_bt_count==0);cases++;
    /* ELF32 BHIe RDDM dump: walk Hexagon allocframe [prev_fp, lr] stack chain. */
    init();assert(run(&s)==GWM_OK && gwm_start_channels(&io,&s)==GWM_OK);
    h.reg[0x48/4]=0xff05;h.reg[0x228/4]=3;h.reg[0x230/4]=0x5000du;
    h.reg[0x234/4]=1u;h.reg[0x238/4]=0x01500709u;h.reg[0x23c/4]=0x4d8u;
    h.reg[0x478/4]=0x80000002u;
    {
        unsigned char *rd=h.arena+GWM_RDDM_DATA;
        memset(rd,0,0x40000);
        rd[0]=0x7f;rd[1]='E';rd[2]='L';rd[3]='F';rd[4]=1;rd[5]=1;
        gwm_put32(rd+28,52u);rd[42]=32;rd[43]=0;rd[44]=2;rd[45]=0;
        /* PH[0]: Q6-SFR at offset 0x1000, vaddr 0x01472000, ro (flags=4). */
        gwm_put32(rd+52,1u);gwm_put32(rd+56,0x1000u);gwm_put32(rd+60,0x01472000u);
        gwm_put32(rd+68,0x1000u);gwm_put32(rd+72,0x1000u);gwm_put32(rd+76,4u);
        memcpy(rd+0x1200,"Asserted in:0x1f26a9c:0x1f269ac, line#386\n",42);
        /* PH[1]: Q6 stack RAM at offset 0x24000 (>128KiB), vaddr 0x01580000, rw (flags=6). */
        gwm_put32(rd+84,1u);gwm_put32(rd+88,0x24000u);gwm_put32(rd+92,0x01580000u);
        gwm_put32(rd+100,0x2000u);gwm_put32(rd+104,0x2000u);gwm_put32(rd+108,6u);
        /* Spilled words right below crashing frame + 3-frame allocframe chain. */
        gwm_put32(rd+0x24000+0x1f0,0x11u);gwm_put32(rd+0x24000+0x1f4,0x22u);
        gwm_put32(rd+0x24000+0x1f8,0x33u);gwm_put32(rd+0x24000+0x1fc,0x44u);
        gwm_put32(rd+0x24000+0x200,0x01580240u);gwm_put32(rd+0x24000+0x204,0x01f269acu);
        gwm_put32(rd+0x24000+0x240,0x015802c0u);gwm_put32(rd+0x24000+0x244,0x018b0754u);
        gwm_put32(rd+0x24000+0x2c0,0x01580340u);gwm_put32(rd+0x24000+0x2c4,0x018b67a4u);
        gwm_put32(rd+0x24000+0x340,0x00000000u);gwm_put32(rd+0x24000+0x344,0x018b4f18u);
    }
    assert(gwm_poll(&io,&s,32)==GWM_REGISTER && !h.master);
    assert(s.rddm_elf_phnum==2 && s.rddm_bt_mode==3 && s.rddm_bt_count==3);
    assert(s.rddm_bt[0]==0x018b0754u && s.rddm_bt[1]==0x018b67a4u && s.rddm_bt[2]==0x018b4f18u);
    assert(s.rddm_frame[0]==0x11u && s.rddm_frame[1]==0x22u && s.rddm_frame[2]==0x33u && s.rddm_frame[3]==0x44u);cases++;
    /* Qualcomm WCN7850 BHIe rddm_header (version=1, header_size=0x208, 8x64B table):
     * Q6-SFR at 0x208 + self-verified 4 MiB Q6-SRAM at 0x01400000 + 0x0140eaa8 err_fatal. */
    init();assert(run(&s)==GWM_OK && gwm_start_channels(&io,&s)==GWM_OK);
    h.reg[0x48/4]=0xff05;h.reg[0x228/4]=3;h.reg[0x230/4]=0x5000du;h.reg[0x478/4]=0xb4037a68u;
    {
        unsigned char *rd=h.arena+GWM_RDDM_DATA;
        memset(rd,0,0x420000);
        gwm_put32(rd,1u);gwm_put32(rd+4,0x208u);
        /* Entry 0: Q6-SFR (size=0x100) at offset 0x208. */
        gwm_put64(rd+8,0x01564f60ull);gwm_put64(rd+16,0ull);gwm_put64(rd+24,0x100ull);
        memcpy(rd+32,"Q6-SFR",7);memcpy(rd+52,"Q6-SFR.bin",11);
        /* Entry 1: Q6-SRAM (vaddr=0x01400000, size=0x400000) padded to 0x1000 to exercise self-calibration! */
        gwm_put64(rd+72,0x01400000ull);gwm_put64(rd+80,0x01400000ull);gwm_put64(rd+88,0x400000ull);
        memcpy(rd+96,"Q6-SRAM",8);memcpy(rd+116,"Q6-SRAM.bin",12);
        memcpy(rd+0x208,"Asserted in:0x1f26a9c:0x1f269ac, line#386\n",42);
        /* Place Q6-SRAM payload at page-aligned 0x1000 with cmnos_thread_patch.c anchor + 0x0140eaa8 err words. */
        unsigned char *sram=rd+0x1000;
        memcpy(sram+0x100709,"cmnos_thread_patch.c",21);
        gwm_put32(sram+0x00eaa8+132,0xaaaa0001u);gwm_put32(sram+0x00eaa8+136,0xbbbb0002u);
        gwm_put32(sram+0x00eaa8+140,0xcccc0003u);gwm_put32(sram+0x00eaa8+156,0xdddd0004u);
        /* Hexagon allocframe chain inside Q6-SRAM stack at 0x01580200. */
        gwm_put32(sram+0x1801f0,0x4u);gwm_put32(sram+0x1801f4,0x0u);
        gwm_put32(sram+0x1801f8,0x0u);gwm_put32(sram+0x1801fc,0x100u);
        gwm_put32(sram+0x180200,0x01580240u);gwm_put32(sram+0x180204,0x01f269acu);
        gwm_put32(sram+0x180240,0x01580280u);gwm_put32(sram+0x180244,0x018b0754u);
        gwm_put32(sram+0x180280,0x00000000u);gwm_put32(sram+0x180284,0x018b67a4u);
    }
    assert(gwm_poll(&io,&s,32)==GWM_REGISTER && !h.master);
    assert(s.rddm_elf_phnum==8 && s.rddm_bt_mode==1 && s.rddm_sram_verified==1);
    assert(s.rddm_sfr_size==0x100u && s.rddm_sram_base==0x01400000u && s.rddm_sram_size==0x400000u && s.rddm_sram_off==0x1000u);
    assert(s.rddm_bt_count==2 && s.rddm_bt[0]==0x018b0754u && s.rddm_bt[1]==0x018b67a4u);
    assert(s.rddm_frame[0]==4u && s.rddm_frame[1]==0u && s.rddm_frame[2]==0u && s.rddm_frame[3]==0x100u);
    assert(s.rddm_err[0]==0xaaaa0001u && s.rddm_err[1]==0xbbbb0002u && s.rddm_err[2]==0xcccc0003u && s.rddm_err[3]==0xdddd0004u);cases++;
    /* Qualcomm rddm_header fallback scan (mode=2) when target_lr is saved without a valid FP link. */
    init();assert(run(&s)==GWM_OK && gwm_start_channels(&io,&s)==GWM_OK);
    h.reg[0x48/4]=0xff05;h.reg[0x228/4]=3;h.reg[0x478/4]=0xb4037a68u;
    {
        unsigned char *rd=h.arena+GWM_RDDM_DATA;
        memset(rd,0,0x420000);
        gwm_put32(rd,1u);gwm_put32(rd+4,0x208u);
        gwm_put64(rd+8,0x01564f60ull);gwm_put64(rd+24,0x100ull);
        gwm_put64(rd+72,0x01400000ull);gwm_put64(rd+88,0x400000ull);
        memcpy(rd+0x208,"Asserted in:0x1f26a9c:0x1f269ac, line#386\n",42);
        unsigned char *sram=rd+0x308;
        memcpy(sram+0x072278,"Q6-SFR",7);
        gwm_put32(sram+0x190014,0x01f269acu);
        gwm_put32(sram+0x190020,0x018ade28u);
        gwm_put32(sram+0x190038,0x01d25584u);
    }
    assert(gwm_poll(&io,&s,32)==GWM_REGISTER && !h.master);
    assert(s.rddm_sram_verified==1 && s.rddm_sram_off==0x308u && s.rddm_bt_mode==2);
    assert(s.rddm_bt_count==2 && s.rddm_bt[0]==0x018ade28u && s.rddm_bt[1]==0x01d25584u);cases++;
    /* Malformed ELF32 RDDM (overflowing phnum) fails closed without OOB reads. */
    init();assert(run(&s)==GWM_OK && gwm_start_channels(&io,&s)==GWM_OK);
    h.reg[0x48/4]=0xff05;h.reg[0x228/4]=3;h.reg[0x478/4]=0x80000002u;
    {
        unsigned char *rd=h.arena+GWM_RDDM_DATA;
        memset(rd,0,0x2000);
        rd[0]=0x7f;rd[1]='E';rd[2]='L';rd[3]='F';rd[4]=1;rd[5]=1;
        gwm_put32(rd+28,52u);rd[42]=32;rd[44]=99;
        memcpy(rd+0x200,"Asserted in:0x1f26a9c:0x1f269ac, line#386\n",42);
    }
    assert(gwm_poll(&io,&s,32)==GWM_REGISTER && !h.master);
    assert(s.rddm_elf_phnum==0 && s.rddm_bt_count==0 && s.rddm_frame[0]==0x464c457fu);cases++;
    /* type==0x20 state-change events log BEFORE chdb+127*8 write or gwm_snapshot(), and update mhi_status. */
    init();assert(run(&s)==GWM_OK && gwm_start_channels(&io,&s)==GWM_OK);
    h.reg[0x48/4]=0x201;
    unsigned pre_writes=h.writes;
    post_event(0,0x20,0,3,0,0);
    assert(gwm_poll(&io,&s,32)==GWM_OK);
    assert(s.mhi_status==0x201 && s.state_ev_count==1 && s.last_state_ev_ring==0 && s.last_state_ev_code==3);
    assert(h.state_logs==1 && h.last_state_code==3 && h.last_state_status==0x201 && h.last_state_writes_before==pre_writes);
    assert(h.writes>pre_writes);
    /* SYS_ERR (code==0xff) logs BEFORE gwm_snapshot()/gwm_stop(). */
    h.reg[0x48/4]=0xff01;pre_writes=h.writes;
    post_event(0,0x20,0,0xff,0,0);
    assert(gwm_poll(&io,&s,32)==GWM_STATE_TIMEOUT && !h.master);
    assert(s.state_ev_count==2 && s.last_state_ev_code==0xff);
    assert(h.state_logs==2 && h.last_state_code==0xff && h.last_state_status==0xff01 && h.last_state_writes_before==pre_writes);cases++;
    free(h.arena);free(h.image);
    printf("Wi-Fi MHI boot: %u firmware-byte, vector, state, timeout and DMA-lifetime cases passed\n",cases);
}
