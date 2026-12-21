/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Polling MHI/BHI/BHIE transport for WCN7850. Wire layout and sequencing:
 * Linux v6.12 drivers/bus/mhi/{common.h,host/boot.c,host/pm.c} and ath12k/mhi.c.
 * Zero-initialize gwm_state before its first use; never reuse a quarantined
 * arena. One caller serializes access. The platform must establish an isolated DMA
 * arena and an owned MSI sink before master() may grant bus mastering.
 */
#ifndef GIULIA_WIFI_MHI_H
#define GIULIA_WIFI_MHI_H
#include <stdint.h>
#include <stddef.h>

#define GWM_CHANNELS 128u
#define GWM_CTX_SIZE 44u
#define GWM_CCA 0u
#define GWM_ECA 0x1800u
#define GWM_CRC 0x1880u
#define GWM_COMMAND 0x2000u
#define GWM_CONTROL 0x3000u
#define GWM_DATA 0x4000u
#define GWM_TX_RING 0x5000u
#define GWM_RX_RING 0x5400u
#define GWM_MSI_SINK 0x6000u
#define GWM_VECTOR 0x7000u
#define GWM_RDDM_VECTOR 0x7800u
#define GWM_RX_DATA 0x10000u
#define GWM_TX_DATA 0x90000u
#define GWM_FIRMWARE 0x200000u
#define GWM_RDDM_DATA 0xa00000u
#define GWM_RDDM_BYTES 0x780000u
#define GWM_RDDM_SCAN_BYTES 0x20000u
#define GWM_RDDM_SFR_MAX 160u
#define GWM_PACKET 8192u
#define GWM_SEGMENT 0x80000u
#define GWM_TIMEOUT_MS 10000u
enum gwm_error { GWM_OK,GWM_ARGUMENT,GWM_DMA_NOT_READY,GWM_IMAGE_REJECTED,
    GWM_REGISTER,GWM_INHERITED,GWM_BHI_ERROR,GWM_BHI_TIMEOUT,GWM_READY_TIMEOUT,
    GWM_STATE_TIMEOUT,GWM_BHIE_ERROR,GWM_BHIE_TIMEOUT,GWM_EVENT_CORRUPT,
    GWM_RING_FULL,GWM_COMMAND_ERROR,GWM_COMMAND_TIMEOUT,GWM_SHUTDOWN_FAILED };
enum gwm_stage { GWM_PROBE=1,GWM_BHI,GWM_READY,GWM_M0,GWM_BHIE,GWM_MISSION,GWM_CHANNEL_START,GWM_RUNNING,GWM_STOPPED };
struct gwm_io {
    void *context;
    uint32_t (*read)(void *,uint32_t);
    void (*write)(void *,uint32_t,uint32_t);
    void (*delay)(void *,unsigned);
    int (*dma_ready)(void *,uint64_t,size_t);
    int (*master)(void *,int);
    int (*verify_image)(void *,const void *,size_t,unsigned);
    void (*sync)(void *,size_t,size_t,int);
    void (*receive)(void *,const void *,size_t);
    unsigned char *memory;
    uint64_t dma_base;
    size_t dma_bytes;
    uint32_t bar_bytes;
    void (*state_log)(void *,unsigned,unsigned,uint32_t);
};
struct gwm_state {
    uint32_t stage,error,soc,major,bhi,bhie,chdb,erdb,ee,bhi_status,bhie_status;
    uint32_t last_register,last_value,sequence;
    uint32_t mhi_status,bhi_ee,bhi_errcode,bhi_errdbg[3],rddm_status,rddm_armed;
    uint32_t last_state_ev_ring,last_state_ev_code;
    unsigned state_ev_count;
    uint32_t rddm_bt[6],rddm_frame[4],rddm_err[4];
    uint32_t rddm_sfr_size,rddm_sram_base,rddm_sram_size,rddm_sram_off;
    unsigned rddm_bt_count,rddm_bt_mode,rddm_elf_phnum,rddm_sram_verified;
    char rddm_sfr[GWM_RDDM_SFR_MAX];
    unsigned bus_master,quarantined,running;
    unsigned ev_cons[2],ev_free[2],cmd_wp,cmd_pending,cmd_slot,cmd_channel,cmd_result;
    unsigned tx_wp,tx_rp,rx_wp,rx_rp;
};
/* The uncached DMA mapping has device-memory alignment rules. Even a byte loop
 * can become an unaligned word/vector access without volatile (observed in the
 * BHIE vector length's zero bytes). Keep the wire helpers byte-exact. */
static inline void gwm_copy(void *to,const void *from,size_t n)
{ volatile unsigned char *d=(volatile unsigned char *)to;const volatile unsigned char *s=(const volatile unsigned char *)from;while(n--) *d++=*s++; }
static inline void gwm_zero(void *p,size_t n)
{ volatile unsigned char *d=(volatile unsigned char *)p;while(n--) *d++=0; }
static inline uint16_t gwm_u16(const volatile unsigned char *p)
{ return (uint16_t)((uint16_t)p[0]|((uint16_t)p[1]<<8)); }
static inline uint32_t gwm_u32(const volatile unsigned char *p)
{ return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); }
static inline uint64_t gwm_u64(const volatile unsigned char *p)
{ return (uint64_t)gwm_u32(p)|((uint64_t)gwm_u32(p+4)<<32); }
static inline void gwm_put32(volatile unsigned char *p,uint32_t v)
{ for(unsigned i=0;i<4;i++) p[i]=(unsigned char)(v>>(8*i)); }
static inline void gwm_put64(volatile unsigned char *p,uint64_t v)
{ for(unsigned i=0;i<8;i++) p[i]=(unsigned char)(v>>(8*i)); }
static inline int gwm_reg_valid(const struct gwm_io *b,uint32_t reg,unsigned bytes)
{ return !(reg&3) && bytes<=b->bar_bytes && reg<=b->bar_bytes-bytes; }
static inline uint32_t gwm_read(const struct gwm_io *b,struct gwm_state *s,uint32_t reg)
{
    s->last_register=reg;
    s->last_value=gwm_reg_valid(b,reg,4)?b->read(b->context,reg):0xffffffffu;
    return s->last_value;
}
static inline void gwm_write(const struct gwm_io *b,uint32_t reg,uint32_t v)
{ if(gwm_reg_valid(b,reg,4)) b->write(b->context,reg,v); }
static inline void gwm_write64(const struct gwm_io *b,uint32_t reg,uint64_t v)
{ if(gwm_reg_valid(b,reg,8)) {gwm_write(b,reg+4,(uint32_t)(v>>32));gwm_write(b,reg,(uint32_t)v);} }
static inline int gwm_memory(const struct gwm_io *b,uint64_t address,size_t bytes)
{ return address>=b->dma_base && bytes<=b->dma_bytes && address-b->dma_base<=b->dma_bytes-bytes; }
static inline void gwm_sync(const struct gwm_io *b,size_t offset,size_t bytes,int to_device)
{ if(offset<=b->dma_bytes && bytes<=b->dma_bytes-offset) b->sync(b->context,offset,bytes,to_device); }
static inline void gwm_context(const struct gwm_io *b,unsigned at,unsigned cfg,unsigned type,
                               unsigned event,unsigned ring,unsigned count)
{
    unsigned char *p=b->memory+at;gwm_zero(p,GWM_CTX_SIZE);
    gwm_put32(p,cfg);gwm_put32(p+4,type);gwm_put32(p+8,event);
    gwm_put64(p+12,b->dma_base+ring);gwm_put64(p+20,count*16u);
    gwm_put64(p+28,b->dma_base+ring);gwm_put64(p+36,b->dma_base+ring);
}
static inline int gwm_stop(const struct gwm_io *b,struct gwm_state *s)
{
    s->running=0;
    if(!s->bus_master) {s->stage=GWM_STOPPED;return 1;}
    uint32_t control=gwm_read(b,s,0x38);
    if(control!=0xffffffffu) gwm_write(b,0x38,control|2u);
    /* master(0) must read back BME=0 and drain PCIe pending transactions. */
    if(!b->master(b->context,0)) {s->quarantined=1;return 0;}
    s->bus_master=0;s->stage=GWM_STOPPED;return 1;
}
static inline int gwm_match_volatile(const volatile unsigned char *p,size_t left,const char *needle)
{
    size_t i=0;
    while(needle[i]) {
        if(i>=left || p[i]!=(unsigned char)needle[i]) return 0;
        i++;
    }
    return 1;
}
/* Byte-exact volatile scanner for Q6-SFR crash strings in uncached RDDM DMA. */
static inline void gwm_extract_sfr(const volatile unsigned char *buf,size_t len,char *out,size_t cap)
{
    if(!out || !cap) return;
    out[0]=0;
    if(!buf || !len || cap<2) return;
    static const char *const markers[]={"Asserted in","ERR_FATAL","EXCEP","ASSERT","Assert","Q6-SFR"};
    size_t found=len;
    for(unsigned m=0;m<sizeof(markers)/sizeof(markers[0]) && found==len;m++) {
        for(size_t i=0;i<len;i++) {
            if(gwm_match_volatile(buf+i,len-i,markers[m])) {found=i;break;}
        }
    }
    if(found<len) {
        size_t o=0;unsigned bad=0;
        for(size_t i=found;i<len && o<cap-1;i++) {
            unsigned char c=buf[i];
            if(!c) break;
            if(c=='\r' || c=='\n' || c=='\t') c=' ';
            if(c>=0x20 && c<=0x7e) {out[o++]=(char)c;bad=0;}
            else if(++bad>=2) break;
        }
        while(o && out[o-1]==' ') o--;
        out[o]=0;return;
    }
    /* Fallback: record the first 16 bytes in hex so logs prove whether RDDM wrote. */
    static const char hex[]="0123456789abcdef";
    size_t n=len<16?len:16,o=0;
    if(cap>=4+n*2+1) {
        out[o++]='h';out[o++]='e';out[o++]='x';out[o++]=':';
        for(size_t i=0;i<n;i++) {
            unsigned char c=buf[i];
            out[o++]=hex[c>>4];out[o++]=hex[c&15];
        }
        out[o]=0;
    }
}
static inline int gwm_parse_hex32(const char *p,const char **end_out,uint32_t *out)
{
    if(!p || p[0]!='0' || (p[1]!='x' && p[1]!='X')) return 0;
    p+=2;uint32_t v=0;unsigned n=0;
    while(*p && n<8) {
        unsigned d;
        if(*p>='0' && *p<='9') d=(unsigned)(*p-'0');
        else if(*p>='a' && *p<='f') d=(unsigned)(*p-'a'+10);
        else if(*p>='A' && *p<='F') d=(unsigned)(*p-'A'+10);
        else break;
        v=(v<<4)|d;p++;n++;
    }
    if(!n) return 0;
    if(end_out) *end_out=p;
    *out=v;return 1;
}
struct gwm_rddm_seg { uint32_t vaddr,size; size_t off; unsigned writable; };
static inline int gwm_rddm_seg_u32(const volatile unsigned char *buf,size_t len,
                                   const struct gwm_rddm_seg *segs,unsigned seg_count,
                                   uint32_t va,uint32_t *out)
{
    for(unsigned i=0;i<seg_count;i++) {
        if(segs[i].size<4u || segs[i].off>len || segs[i].size>len-segs[i].off) continue;
        if(va<segs[i].vaddr || va-segs[i].vaddr>segs[i].size-4u) continue;
        *out=gwm_u32(buf+segs[i].off+(va-segs[i].vaddr));return 1;
    }
    return 0;
}
static inline int gwm_rddm_verify_sram(const volatile unsigned char *buf,size_t len,
                                       size_t off,uint32_t size)
{
    if(off>len || size>len-off) return 0;
    if(size>=0x100720u && gwm_match_volatile(buf+off+0x100709u,len-(off+0x100709u),"cmnos_thread_patch.c"))
        return 1;
    if(size>=0x072280u && gwm_match_volatile(buf+off+0x072278u,len-(off+0x072278u),"Q6-SFR"))
        return 1;
    return 0;
}
static inline int gwm_rddm_walk_allocframe(const volatile unsigned char *buf,size_t len,
                                           const struct gwm_rddm_seg *segs,unsigned seg_count,
                                           uint32_t target_lr,struct gwm_state *s)
{
    unsigned char lr_lo=(unsigned char)(target_lr&0xffu);
    for(unsigned i=0;i<seg_count;i++) {
        if(!segs[i].writable || segs[i].size<8u || segs[i].off>len || segs[i].size>len-segs[i].off) continue;
        uint32_t align=(8u-(segs[i].vaddr&7u))&7u;
        for(uint32_t off=align;off<=segs[i].size-8u;off+=8u) {
            if(buf[segs[i].off+off+4u]!=lr_lo) continue;
            if(gwm_u32(buf+segs[i].off+off+4u)!=target_lr) continue;
            uint32_t cur_va=segs[i].vaddr+off;
            uint32_t prev_fp=gwm_u32(buf+segs[i].off+off);
            if((prev_fp&7u) || prev_fp<=cur_va || prev_fp-cur_va>0x1000u) continue;
            uint32_t caller_lr=0;
            if(!gwm_rddm_seg_u32(buf,len,segs,seg_count,prev_fp+4u,&caller_lr)) continue;
            if(caller_lr<0x01000000u || caller_lr>=0x02000000u || (caller_lr&3u)) continue;
            uint32_t fp=prev_fp;
            for(unsigned depth=0;depth<6;depth++) {
                uint32_t nfp=0,nlr=0;
                if(!gwm_rddm_seg_u32(buf,len,segs,seg_count,fp,&nfp) ||
                   !gwm_rddm_seg_u32(buf,len,segs,seg_count,fp+4u,&nlr)) break;
                if(nlr<0x01000000u || nlr>=0x02000000u || (nlr&3u)) break;
                s->rddm_bt[s->rddm_bt_count++]=nlr;
                if((nfp&7u) || nfp<=fp || nfp-fp>0x2000u) break;
                fp=nfp;
            }
            if(off>=16u) {
                for(unsigned k=0;k<4;k++) s->rddm_frame[k]=gwm_u32(buf+segs[i].off+off-16u+k*4u);
            } else {
                for(unsigned k=0;k<4;k++) (void)gwm_rddm_seg_u32(buf,len,segs,seg_count,prev_fp+8u+k*4u,&s->rddm_frame[k]);
            }
            return s->rddm_bt_count>0;
        }
    }
    return 0;
}
static inline int gwm_rddm_scan_stack_fallback(const volatile unsigned char *buf,size_t len,
                                               const struct gwm_rddm_seg *segs,unsigned seg_count,
                                               uint32_t target_pc,uint32_t target_lr,struct gwm_state *s)
{
    uint32_t needles[2]={target_lr,target_pc};
    for(unsigned ni=0;ni<2;ni++) {
        uint32_t needle=needles[ni];
        if(!needle || (needle&3u)) continue;
        unsigned char lo=(unsigned char)(needle&0xffu);
        for(unsigned i=0;i<seg_count;i++) {
            if(!segs[i].writable || segs[i].size<0x1000u || segs[i].off>len || segs[i].size>len-segs[i].off) continue;
            for(uint32_t off=0;off<=segs[i].size-4u;off+=4u) {
                uint32_t va=segs[i].vaddr+off;
                if(va>=0x01418000u && va<0x01424000u) continue; /* skip ROM patch table */
                if(buf[segs[i].off+off]!=lo) continue;
                if(gwm_u32(buf+segs[i].off+off)!=needle) continue;
                uint32_t lo_off=off>=0x40u?off-0x40u:0u;
                uint32_t hi_off=off+0x200u<=segs[i].size?off+0x200u:segs[i].size;
                for(uint32_t q=lo_off;q+4u<=hi_off && s->rddm_bt_count<6;q+=4u) {
                    if(q==off) continue;
                    uint32_t w=gwm_u32(buf+segs[i].off+q);
                    if(w<0x01200000u || w>=0x01ff0000u || (w&3u)) continue;
                    if(w==target_lr || w==target_pc) continue;
                    unsigned dup=0;
                    for(unsigned k=0;k<s->rddm_bt_count;k++) if(s->rddm_bt[k]==w) dup=1;
                    if(!dup) s->rddm_bt[s->rddm_bt_count++]=w;
                }
                if(off>=16u) {
                    for(unsigned k=0;k<4;k++) s->rddm_frame[k]=gwm_u32(buf+segs[i].off+off-16u+k*4u);
                } else if(off+16u<=segs[i].size) {
                    for(unsigned k=0;k<4;k++) s->rddm_frame[k]=gwm_u32(buf+segs[i].off+off+k*4u);
                }
                if(s->rddm_bt_count) return 1;
            }
        }
    }
    return 0;
}
/* Parse Qualcomm BHIe rddm_header (version=1, 64-byte rddm_table_info entries:
 * Q6-SFR + contiguous 4 MiB Q6-SRAM at 0x01400000) or ELF32 fallback within
 * [0..0x1000), then walk Hexagon allocframe [prev_fp, lr] stack chain from
 * "Asserted in:0x<pc>:0x<lr>". */
static inline void gwm_extract_rddm_bt(const volatile unsigned char *buf,size_t len,struct gwm_state *s)
{
    s->rddm_bt_count=0;s->rddm_bt_mode=0;s->rddm_elf_phnum=0;s->rddm_sram_verified=0;
    s->rddm_sfr_size=0;s->rddm_sram_base=0;s->rddm_sram_size=0;s->rddm_sram_off=0;
    for(unsigned i=0;i<6;i++) s->rddm_bt[i]=0;
    for(unsigned i=0;i<4;i++) {s->rddm_frame[i]=0;s->rddm_err[i]=0;}
    if(!buf || len<16) return;
    for(unsigned i=0;i<4;i++) s->rddm_frame[i]=gwm_u32(buf+(size_t)i*4u);
    struct gwm_rddm_seg segs[32];
    unsigned seg_count=0,is_elf=0;
    uint32_t ver=gwm_u32(buf),hdr_sz=gwm_u32(buf+4);
    if(ver==1u && hdr_sz>=72u && hdr_sz<=0x1000u && ((hdr_sz-8u)%64u)==0u && hdr_sz<=len) {
        unsigned n=(hdr_sz-8u)/64u;
        if(n>32u) n=32u;
        s->rddm_elf_phnum=n;
        size_t cur_off=hdr_sz;
        for(unsigned i=0;i<n;i++) {
            const volatile unsigned char *ent=buf+8u+(size_t)i*64u;
            uint64_t base64=gwm_u64(ent),sz64=gwm_u64(ent+16u);
            if(i==0 && sz64<=0xffffffffull) s->rddm_sfr_size=(uint32_t)sz64;
            if(base64<0x100000000ull && sz64>=8u && sz64<=len && seg_count<32u) {
                size_t seg_off=cur_off;
                uint32_t vaddr=(uint32_t)base64,size=(uint32_t)sz64;
                if(vaddr==0x01400000u && size>=0x200000u) {
                    size_t cands[4]={cur_off,(cur_off+0xfffu)&~(size_t)0xfffu,0x1000u,hdr_sz};
                    for(unsigned c=0;c<4;c++) {
                        if(gwm_rddm_verify_sram(buf,len,cands[c],size)) {
                            seg_off=cands[c];s->rddm_sram_verified=1u;break;
                        }
                    }
                    if(!s->rddm_sram_verified && len>0x100720u) {
                        size_t scan_end=len-20u<0x140000u?len-20u:0x140000u;
                        for(size_t pos=0x100709u;pos<scan_end;pos++) {
                            if(buf[pos]!='c') continue;
                            if(gwm_match_volatile(buf+pos,len-pos,"cmnos_thread_patch.c")) {
                                size_t cand=pos-0x100709u;
                                if(cand<=len && size<=len-cand) {
                                    seg_off=cand;s->rddm_sram_verified=1u;break;
                                }
                            }
                        }
                    }
                    s->rddm_sram_base=vaddr;s->rddm_sram_size=size;s->rddm_sram_off=(uint32_t)seg_off;
                }
                if(seg_off<=len && size<=len-seg_off) {
                    segs[seg_count].vaddr=vaddr;segs[seg_count].size=size;
                    segs[seg_count].off=seg_off;segs[seg_count].writable=1u;
                    seg_count++;
                }
            }
            if(sz64<=len && cur_off<=len-(size_t)sz64) cur_off+=(size_t)sz64;
            else cur_off=len;
        }
        /* Capture amss20.bin Q6 coredump/err_fatal words at 0x0140eaa8 (+132,+136,+140,+156). */
        const uint32_t err_offs[4]={132u,136u,140u,156u};
        for(unsigned k=0;k<4;k++) (void)gwm_rddm_seg_u32(buf,len,segs,seg_count,0x0140eaa8u+err_offs[k],&s->rddm_err[k]);
    } else {
        size_t max_elf=len>=52u?(len-52u<0x1000u?len-52u:0x1000u):0u;
        for(size_t eb=0;eb<=max_elf && len>=52u;eb+=4u) {
            if(buf[eb]!=0x7fu || buf[eb+1u]!='E' || buf[eb+2u]!='L' || buf[eb+3u]!='F' ||
               buf[eb+4u]!=1u || buf[eb+5u]!=1u) continue;
            size_t elen=len-eb;
            uint32_t phoff=gwm_u32(buf+eb+28u),phentsz=gwm_u16(buf+eb+42u),phnum=gwm_u16(buf+eb+44u);
            if(phentsz<32u || !phnum || phnum>64u || phoff>elen ||
               (size_t)phnum*phentsz>elen-phoff) break;
            s->rddm_elf_phnum=phnum;is_elf=1u;
            for(uint32_t i=0;i<phnum && seg_count<32u;i++) {
                size_t ph=eb+(size_t)phoff+(size_t)i*phentsz;
                if(gwm_u32(buf+ph)!=1u) continue;
                uint32_t p_off=gwm_u32(buf+ph+4u),p_vaddr=gwm_u32(buf+ph+8u);
                uint32_t p_filesz=gwm_u32(buf+ph+16u),p_flags=gwm_u32(buf+ph+24u);
                if(p_filesz<4u || p_off>elen || p_filesz>elen-p_off) continue;
                segs[seg_count].vaddr=p_vaddr;segs[seg_count].size=p_filesz;
                segs[seg_count].off=eb+p_off;segs[seg_count].writable=(p_flags&2u)!=0u;
                seg_count++;
            }
            break;
        }
    }
    if(!seg_count) return;
    uint32_t target_pc=0,target_lr=0;
    const char *p=s->rddm_sfr;
    size_t sfr_pos=0;
    while(sfr_pos+12u<sizeof(s->rddm_sfr) && p[sfr_pos] &&
          !gwm_match_volatile((const volatile unsigned char *)(p+sfr_pos),sizeof(s->rddm_sfr)-sfr_pos,"Asserted in:"))
        sfr_pos++;
    if(sfr_pos+12u>=sizeof(s->rddm_sfr) || !p[sfr_pos]) return;
    const char *q=p+sfr_pos+12u;
    if(!gwm_parse_hex32(q,&q,&target_pc) || *q!=':' ||
       !gwm_parse_hex32(q+1,&q,&target_lr) || !target_lr || (target_lr&3u)) return;
    if(gwm_rddm_walk_allocframe(buf,len,segs,seg_count,target_lr,s)) {
        s->rddm_bt_mode=is_elf?3u:1u;return;
    }
    if(gwm_rddm_scan_stack_fallback(buf,len,segs,seg_count,target_pc,target_lr,s))
        s->rddm_bt_mode=2u;
}
/* Arm BHIe RXVEC for 7.5 MiB RDDM capture (Ace 5 DT qcom,wlan-ramdump-dynamic)
 * inside the unused upper MHI slice [0xa00000..0x1180000) before CE at 0x1200000. */
static inline void gwm_arm_rddm(const struct gwm_io *b,struct gwm_state *s,size_t fw_bytes)
{
    if(fw_bytes>GWM_RDDM_DATA-GWM_FIRMWARE ||
       b->dma_bytes<GWM_RDDM_DATA+GWM_RDDM_BYTES) return;
    unsigned entries=(unsigned)(GWM_RDDM_BYTES/GWM_SEGMENT);
    gwm_zero(b->memory+GWM_RDDM_VECTOR,entries*16u);
    gwm_zero(b->memory+GWM_RDDM_DATA,GWM_RDDM_SCAN_BYTES);
    for(unsigned i=0;i<entries;i++) {
        gwm_put64(b->memory+GWM_RDDM_VECTOR+i*16u,b->dma_base+GWM_RDDM_DATA+(size_t)i*GWM_SEGMENT);
        gwm_put64(b->memory+GWM_RDDM_VECTOR+i*16u+8u,GWM_SEGMENT);
    }
    gwm_sync(b,GWM_RDDM_VECTOR,entries*16u,1);
    gwm_sync(b,GWM_RDDM_DATA,GWM_RDDM_SCAN_BYTES,1);
    uint32_t value=gwm_read(b,s,s->bhie+0x70);
    if(value==0xffffffffu) return;
    uint32_t rseq=(s->sequence+1u)&0x3fffffffu;if(!rseq) rseq=1u;
    gwm_write64(b,s->bhie+0x60,b->dma_base+GWM_RDDM_VECTOR);
    gwm_write(b,s->bhie+0x68,entries*16u);
    gwm_write(b,s->bhie+0x70,(value&0xc0000000u)|rseq);
    s->rddm_armed=1;
}
/* Capture MHISTATUS, BHI crash/debug registers, and Q6-SFR RDDM reason before MHI reset. */
static inline void gwm_snapshot(const struct gwm_io *b,struct gwm_state *s)
{
    uint32_t saved_reg=s->last_register,saved_val=s->last_value;
    s->mhi_status=gwm_read(b,s,0x48);
    if(s->bhi>=0xb0 && gwm_reg_valid(b,s->bhi,0x40)) {
        s->bhi_ee=gwm_read(b,s,s->bhi+0x28);
        s->bhi_errcode=gwm_read(b,s,s->bhi+0x30);
        s->bhi_errdbg[0]=gwm_read(b,s,s->bhi+0x34);
        s->bhi_errdbg[1]=gwm_read(b,s,s->bhi+0x38);
        s->bhi_errdbg[2]=gwm_read(b,s,s->bhi+0x3c);
    }
    if(s->bhi_ee==3 && s->rddm_armed && s->bhie>=0xb0 && gwm_reg_valid(b,s->bhie,0x7c)) {
        for(unsigned i=0;i<1500;i++) {
            s->rddm_status=gwm_read(b,s,s->bhie+0x78);
            if(s->rddm_status==0xffffffffu || (s->rddm_status>>30)==2 || (s->rddm_status>>30)==3) break;
            b->delay(b->context,1000);
        }
        if((s->rddm_status>>30)==2) {
            gwm_sync(b,GWM_RDDM_DATA,GWM_RDDM_BYTES,0);
            gwm_extract_sfr(b->memory+GWM_RDDM_DATA,GWM_RDDM_SCAN_BYTES,s->rddm_sfr,sizeof(s->rddm_sfr));
            gwm_extract_rddm_bt(b->memory+GWM_RDDM_DATA,GWM_RDDM_BYTES,s);
        }
    }
    s->last_register=saved_reg;s->last_value=saved_val;
}
static inline int gwm_fail(const struct gwm_io *b,struct gwm_state *s,unsigned error)
{
    unsigned stage=s->stage;s->error=error;
    gwm_snapshot(b,s);
    if(!gwm_stop(b,s)) s->quarantined=1;
    s->stage=stage;return (int)error;
}
static inline int gwm_wait(const struct gwm_io *b,struct gwm_state *s,uint32_t reg,
                           uint32_t mask,uint32_t expected,unsigned timeout_ms)
{
    for(unsigned i=0;i<timeout_ms;i++) {
        uint32_t value=gwm_read(b,s,reg);
        if(value==0xffffffffu) return -1;
        if((value&mask)==expected) return 1;
        b->delay(b->context,1000);
    }
    return 0;
}
static inline int gwm_probe(const struct gwm_io *b,struct gwm_state *s)
{
    if(!b || !s || !b->read || !b->write || !b->delay || !b->master ||
       !b->dma_ready || !b->verify_image || !b->sync || !b->memory ||
       b->dma_bytes<0x1400000 || b->dma_bytes>0x4000000 ||
       (b->dma_base&0x3fff) || b->dma_base>0xffffffffffull-b->dma_bytes || b->bar_bytes<0x1000)
        return GWM_ARGUMENT;
    if(s->bus_master || s->quarantined || s->running) return GWM_INHERITED;
    gwm_zero(s,sizeof(*s));s->stage=GWM_PROBE;
    s->soc=gwm_read(b,s,0x224);s->major=(s->soc>>8)&15u;
    s->bhi=gwm_read(b,s,0x28);s->bhie=gwm_read(b,s,0x2c);
    if(s->soc==0xffffffffu || !s->soc || (s->major!=1 && s->major!=2) ||
       s->bhi<0xb0 || s->bhie<0xb0 || !gwm_reg_valid(b,s->bhi,0xc8) ||
       !gwm_reg_valid(b,s->bhie,0x7c)) {s->error=GWM_REGISTER;return GWM_REGISTER;}
    s->ee=gwm_read(b,s,s->bhi+0x28);
    if(s->ee!=0) {s->error=GWM_INHERITED;return GWM_INHERITED;}
    return GWM_OK;
}
static inline int gwm_configure(const struct gwm_io *b,struct gwm_state *s)
{
    uint32_t cfg=gwm_read(b,s,0x10);
    s->chdb=gwm_read(b,s,0x18);s->erdb=gwm_read(b,s,0x20);
    if(cfg==0xffffffffu || s->chdb<0x100 || s->erdb<0x100 || (s->chdb&7) || (s->erdb&7) ||
       !gwm_reg_valid(b,s->chdb,128*8) || !gwm_reg_valid(b,s->erdb,2*8)) return 0;
    gwm_context(b,GWM_CRC,0,0,0,GWM_COMMAND,128);
    gwm_context(b,GWM_ECA,0,1,0,GWM_CONTROL,32);
    gwm_context(b,GWM_ECA+44,0,1,0,GWM_DATA,256);
    gwm_context(b,20*44,0,1,1,GWM_TX_RING,64);
    gwm_context(b,21*44,0,2,1,GWM_RX_RING,64);
    s->ev_free[0]=31;s->ev_free[1]=255;
    gwm_put64(b->memory+GWM_ECA+36,b->dma_base+GWM_CONTROL+31*16);
    gwm_put64(b->memory+GWM_ECA+44+36,b->dma_base+GWM_DATA+255*16);
    gwm_sync(b,0,GWM_FIRMWARE,1);
    gwm_write64(b,0x58,b->dma_base+GWM_CCA);gwm_write64(b,0x60,b->dma_base+GWM_ECA);
    gwm_write64(b,0x68,b->dma_base+GWM_CRC);
    gwm_write64(b,0x80,b->dma_base);gwm_write64(b,0x88,b->dma_base+b->dma_bytes-1);
    gwm_write64(b,0x98,b->dma_base);gwm_write64(b,0xa0,b->dma_base+b->dma_bytes-1);
    gwm_write(b,0x10,(cfg&0xffffu)|(2u<<16));
    gwm_write64(b,s->erdb,b->dma_base+GWM_CONTROL+31*16);
    gwm_write64(b,s->erdb+8,b->dma_base+GWM_DATA+255*16);
    return 1;
}

/* Upload the exact signed image. Authentication stays with the chip's PBL/SBL;
 * verify_image additionally binds the host bytes to the original ROM catalog. */
static inline int gwm_boot(const struct gwm_io *b,struct gwm_state *s,
                           const void *firmware,size_t bytes,uint32_t sequence)
{
    int rc;uint32_t value;unsigned entries;
    rc=gwm_probe(b,s);if(rc) return rc;
    if(!firmware || bytes<52 || bytes>16*1024*1024 ||
       !b->verify_image(b->context,firmware,bytes,s->major)) {
        s->error=GWM_IMAGE_REJECTED;return GWM_IMAGE_REJECTED;
    }
    if(!b->dma_ready(b->context,b->dma_base,b->dma_bytes)) {
        s->error=GWM_DMA_NOT_READY;return GWM_DMA_NOT_READY;
    }
    gwm_zero(b->memory,GWM_FIRMWARE);gwm_copy(b->memory+GWM_FIRMWARE,firmware,bytes);
    entries=(unsigned)((bytes+GWM_SEGMENT-1)/GWM_SEGMENT);
    for(unsigned i=0;i<entries;i++) {
        size_t offset=(size_t)i*GWM_SEGMENT,length=bytes-offset;
        if(length>GWM_SEGMENT) length=GWM_SEGMENT;
        gwm_put64(b->memory+GWM_VECTOR+i*16,b->dma_base+GWM_FIRMWARE+offset);
        gwm_put64(b->memory+GWM_VECTOR+i*16+8,length);
    }
    gwm_sync(b,0,GWM_FIRMWARE+bytes,1);
    /* Treat a failed enable as potentially partial; always attempt quiescence. */
    s->bus_master=1;
    if(!b->master(b->context,1)) return gwm_fail(b,s,GWM_DMA_NOT_READY);
    s->sequence=(sequence&0x3fffffffu);if(!s->sequence) s->sequence=1;
    s->stage=GWM_BHI;
    gwm_write(b,s->bhi+0x20,0);gwm_write(b,s->bhi+0x2c,0);
    gwm_write64(b,s->bhi+8,b->dma_base+GWM_FIRMWARE);
    gwm_write(b,s->bhi+0x10,(uint32_t)(bytes<GWM_SEGMENT?bytes:GWM_SEGMENT));
    gwm_write(b,s->bhi+0x18,s->sequence);
    for(unsigned i=0;;i++) {
        s->bhi_status=gwm_read(b,s,s->bhi+0x2c);
        if(s->bhi_status==0xffffffffu || (s->bhi_status>>30)==3) return gwm_fail(b,s,GWM_BHI_ERROR);
        if((s->bhi_status>>30)==2) break;
        if(i==GWM_TIMEOUT_MS) return gwm_fail(b,s,GWM_BHI_TIMEOUT);
        b->delay(b->context,1000);
    }
    s->stage=GWM_READY;
    if(gwm_wait(b,s,0x38,2,0,GWM_TIMEOUT_MS)!=1 || gwm_wait(b,s,0x48,1,1,GWM_TIMEOUT_MS)!=1)
        return gwm_fail(b,s,GWM_READY_TIMEOUT);
    if(!gwm_configure(b,s)) return gwm_fail(b,s,GWM_REGISTER);
    value=gwm_read(b,s,0x38);if(value==0xffffffffu) return gwm_fail(b,s,GWM_REGISTER);
    s->stage=GWM_M0;gwm_write(b,0x38,(value&~0xff00u)|0x200u);
    if(gwm_wait(b,s,0x48,0xff04,0x200,GWM_TIMEOUT_MS)!=1) return gwm_fail(b,s,GWM_STATE_TIMEOUT);
    gwm_write64(b,s->chdb+127*8,1);
    s->stage=GWM_BHIE;
    if(gwm_wait(b,s,s->bhi+0x28,0xffffffffu,1,GWM_TIMEOUT_MS)!=1)
        return gwm_fail(b,s,GWM_STATE_TIMEOUT);
    gwm_write64(b,s->bhie+0x2c,b->dma_base+GWM_VECTOR);
    gwm_write(b,s->bhie+0x34,entries*16);
    value=gwm_read(b,s,s->bhie+0x3c);
    if(value==0xffffffffu) return gwm_fail(b,s,GWM_REGISTER);
    s->sequence=(s->sequence+1)&0x3fffffffu;if(!s->sequence)s->sequence=1;
    gwm_write(b,s->bhie+0x3c,(value&0xc0000000u)|s->sequence);
    for(unsigned i=0;;i++) {
        s->bhie_status=gwm_read(b,s,s->bhie+0x44);
        if(s->bhie_status==0xffffffffu || (s->bhie_status>>30)==3) return gwm_fail(b,s,GWM_BHIE_ERROR);
        if((s->bhie_status>>30)==2) break;
        if(i==GWM_TIMEOUT_MS) return gwm_fail(b,s,GWM_BHIE_TIMEOUT);
        b->delay(b->context,1000);
    }
    s->stage=GWM_MISSION;
    if(gwm_wait(b,s,s->bhi+0x28,0xffffffffu,2,GWM_TIMEOUT_MS)!=1) return gwm_fail(b,s,GWM_STATE_TIMEOUT);
    s->ee=2;gwm_arm_rddm(b,s,bytes);return GWM_OK;
}
static inline unsigned gwm_ring_index(uint64_t pointer,uint64_t base,unsigned count)
{
    if(pointer<base || pointer-base>=count*16u || ((pointer-base)&15u)) return count;
    return (unsigned)((pointer-base)/16);
}
static inline int gwm_poll(const struct gwm_io *b,struct gwm_state *s,unsigned budget)
{
    if(!s->bus_master || !budget) return GWM_ARGUMENT;
    uint32_t status=gwm_read(b,s,0x48);
    s->mhi_status=status;
    if(status==0xffffffffu || (status&4)) return gwm_fail(b,s,GWM_REGISTER);
    for(unsigned ring=0;ring<2;ring++) {
        unsigned count=ring?256:32,at=ring?GWM_DATA:GWM_CONTROL;
        unsigned ctx=GWM_ECA+ring*44;
        gwm_sync(b,ctx,44,0);
        uint64_t producer=gwm_u64(b->memory+ctx+28),base=b->dma_base+at;
        unsigned next=gwm_ring_index(producer,base,count);
        if(next==count) return gwm_fail(b,s,GWM_EVENT_CORRUPT);
        while(s->ev_cons[ring]!=next && budget) {
            unsigned pos=s->ev_cons[ring],offset=at+pos*16;
            gwm_sync(b,offset,16,0);
            const unsigned char *event=b->memory+offset;
            uint64_t pointer=gwm_u64(event);
            uint32_t d0=gwm_u32(event+8),d1=gwm_u32(event+12);
            unsigned type=(d1>>16)&255,channel=d1>>24,code=d0>>24,length=d0&65535;
            if(type==0x21) {
                if(ring || !s->cmd_pending || pointer!=b->dma_base+GWM_COMMAND+s->cmd_slot*16)
                    return gwm_fail(b,s,GWM_EVENT_CORRUPT);
                s->cmd_result=code;s->cmd_pending=0;
            } else if(type==0x22) {
                if(!ring || (code!=2 && code!=4)) return gwm_fail(b,s,GWM_EVENT_CORRUPT);
                if(channel==20) {
                    unsigned index=gwm_ring_index(pointer,b->dma_base+GWM_TX_RING,64);
                    unsigned outstanding=(s->tx_wp-s->tx_rp)&63;
                    if(index==64 || !outstanding || ((index-s->tx_rp)&63)>=outstanding)
                        return gwm_fail(b,s,GWM_EVENT_CORRUPT);
                    s->tx_rp=(index+1)&63;
                } else if(channel==21) {
                    unsigned index=gwm_ring_index(pointer,b->dma_base+GWM_RX_RING,64);
                    if(index!=s->rx_rp || !length || length>GWM_PACKET)
                        return gwm_fail(b,s,GWM_EVENT_CORRUPT);
                    uint64_t address=gwm_u64(b->memory+GWM_RX_RING+index*16);
                    uint64_t lower=b->dma_base+GWM_RX_DATA;
                    if(address<lower || address-lower>=64u*GWM_PACKET || ((address-lower)%GWM_PACKET))
                        return gwm_fail(b,s,GWM_EVENT_CORRUPT);
                    unsigned data=(unsigned)(address-b->dma_base);
                    gwm_sync(b,data,length,0);
                    if(b->receive) b->receive(b->context,b->memory+data,length);
                    if(!s->bus_master) return s->error ? (int)s->error : GWM_ARGUMENT;
                    unsigned free_slot=GWM_RX_RING+s->rx_wp*16;
                    gwm_put64(b->memory+free_slot,address);
                    gwm_put32(b->memory+free_slot+8,GWM_PACKET);
                    gwm_put32(b->memory+free_slot+12,0x20200);
                    gwm_sync(b,data,GWM_PACKET,1);gwm_sync(b,free_slot,16,1);
                    s->rx_wp=(s->rx_wp+1)&63;s->rx_rp=(s->rx_rp+1)&63;
                    gwm_put64(b->memory+21*44+36,b->dma_base+GWM_RX_RING+s->rx_wp*16);
                    gwm_sync(b,21*44,44,1);
                    gwm_write64(b,s->chdb+21*8,b->dma_base+GWM_RX_RING+s->rx_wp*16);
                } else return gwm_fail(b,s,GWM_EVENT_CORRUPT);
            } else if(type==0x40) {
                if(ring || code>2) return gwm_fail(b,s,GWM_STATE_TIMEOUT);
                s->ee=code;
            } else if(type==0x20) {
                s->last_state_ev_ring=ring;s->last_state_ev_code=code;s->state_ev_count++;
                if(b->state_log && (code==0xff || code==0 || s->state_ev_count<=8u))
                    b->state_log(b->context,ring,code,status);
                if(ring || code==0xff || code==0) return gwm_fail(b,s,GWM_STATE_TIMEOUT);
                /* Keep the boot/scan transport awake; no unmanaged M2 transition. */
                if(code==3 || code==4) {
                    gwm_write64(b,s->chdb+127*8,1);
                    uint32_t control=gwm_read(b,s,0x38);
                    if(control==0xffffffffu) return gwm_fail(b,s,GWM_REGISTER);
                    gwm_write(b,0x38,(control&~0xff00u)|0x200u);
                }
            } else return gwm_fail(b,s,GWM_EVENT_CORRUPT);
            s->ev_cons[ring]=(pos+1)%count;s->ev_free[ring]=(s->ev_free[ring]+1)%count;
            gwm_put64(b->memory+ctx+36,base+s->ev_free[ring]*16);
            gwm_sync(b,ctx,44,1);
            gwm_write64(b,s->erdb+ring*8,base+s->ev_free[ring]*16);
            budget--;
        }
    }
    return GWM_OK;
}
static inline int gwm_start_channels(const struct gwm_io *b,struct gwm_state *s)
{
    if(s->stage!=GWM_MISSION || s->ee!=2 || !s->bus_master) return GWM_ARGUMENT;
    s->stage=GWM_CHANNEL_START;
    for(unsigned channel=20;channel<=21;channel++) {
        s->cmd_slot=s->cmd_wp;s->cmd_channel=channel;s->cmd_pending=1;s->cmd_result=0;
        unsigned at=GWM_COMMAND+s->cmd_slot*16;
        gwm_put32(b->memory+channel*44,1);
        gwm_put64(b->memory+at,0);gwm_put32(b->memory+at+8,0);
        gwm_put32(b->memory+at+12,(channel<<24)|(18u<<16));
        s->cmd_wp=(s->cmd_wp+1)%128;
        gwm_put64(b->memory+GWM_CRC+36,b->dma_base+GWM_COMMAND+s->cmd_wp*16);
        gwm_sync(b,channel*44,44,1);gwm_sync(b,at,16,1);gwm_sync(b,GWM_CRC,44,1);
        gwm_write64(b,0x70,b->dma_base+GWM_COMMAND+s->cmd_wp*16);
        for(unsigned i=0;s->cmd_pending;i++) {
            int error=gwm_poll(b,s,64);if(error) return error;
            if(!s->cmd_pending) break;
            if(i==GWM_TIMEOUT_MS) return gwm_fail(b,s,GWM_COMMAND_TIMEOUT);
            b->delay(b->context,1000);
        }
        if(s->cmd_result!=1) return gwm_fail(b,s,GWM_COMMAND_ERROR);
    }
    for(unsigned i=0;i<63;i++) {
        unsigned at=GWM_RX_RING+i*16;
        gwm_put64(b->memory+at,b->dma_base+GWM_RX_DATA+i*GWM_PACKET);
        gwm_put32(b->memory+at+8,GWM_PACKET);gwm_put32(b->memory+at+12,0x20200);
    }
    s->rx_wp=63;
    gwm_put64(b->memory+21*44+36,b->dma_base+GWM_RX_RING+63*16);
    gwm_sync(b,GWM_RX_RING,64*16,1);gwm_sync(b,21*44,44,1);
    gwm_write64(b,s->chdb+21*8,b->dma_base+GWM_RX_RING+63*16);
    s->running=1;s->stage=GWM_RUNNING;return GWM_OK;
}
static inline int gwm_send(const struct gwm_io *b,struct gwm_state *s,const void *data,size_t bytes)
{
    if(!s->running || !s->bus_master || !data || !bytes || bytes>GWM_PACKET) return GWM_ARGUMENT;
    unsigned next=(s->tx_wp+1)&63;
    if(next==s->tx_rp) return GWM_RING_FULL;
    unsigned buffer=GWM_TX_DATA+s->tx_wp*GWM_PACKET,descriptor=GWM_TX_RING+s->tx_wp*16;
    gwm_copy(b->memory+buffer,data,bytes);
    gwm_put64(b->memory+descriptor,b->dma_base+buffer);
    gwm_put32(b->memory+descriptor+8,(uint32_t)bytes);gwm_put32(b->memory+descriptor+12,0x20200);
    s->tx_wp=next;
    gwm_put64(b->memory+20*44+36,b->dma_base+GWM_TX_RING+next*16);
    gwm_sync(b,buffer,bytes,1);gwm_sync(b,descriptor,16,1);gwm_sync(b,20*44,44,1);
    gwm_write64(b,s->chdb+20*8,b->dma_base+GWM_TX_RING+next*16);
    return GWM_OK;
}
#endif
