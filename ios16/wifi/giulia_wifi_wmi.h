/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * HTC and WMI TLV transport for WCN7850. Wire definitions and
 * resource defaults: Linux v6.12 ath12k/{htc.h,htc.c,wmi.h,wmi.c,hw.h}.
 * Results originate only in received beacon/probe-response management frames.
 * Station control and data services attach through optional event/HTC hooks.
 */
#ifndef GIULIA_WIFI_WMI_H
#define GIULIA_WIFI_WMI_H
#include "giulia_wifi_qmi.h"
#include "giulia_wifi_regulatory.h"
#define GWW_BSS_MAX 64u
#define GWW_IE_MAX 1024u
#define GWW_SCAN_EV_LOG_MAX 12u
#define GWW_MGMT_RX_LOG_MAX 12u
static const uint16_t gww_scan_frequencies[]={2412,2417,2422,2427,2432,2437,2442,2447,2452,2457,2462,2467,2472,
    5180,5200,5220,5240,5745,5765,5785,5805,5825};
#define GWW_SCAN_CHANNELS (sizeof(gww_scan_frequencies)/sizeof(gww_scan_frequencies[0]))
#define GWW_SCAN_SSID_MAX 10u
#define GWW_SCAN_BSSID_MAX 4u
#define GWW_SCAN_FREQ_MAX 64u
#define GWW_MEM_REQS_MAX 16u
#define GWW_RESOURCE_CONFIG_BYTES 336u
#define GWW_MAX_FRAME 3520u
struct gww_mem_req { uint32_t req_id,unit_size,num_unit_info,num_units,bytes; uint64_t iova; };
struct gww_scan_ssid {uint8_t length,bytes[32];};
struct gww_scan_request {
    unsigned active,connected,home_frequency,ssid_count,bssid_count,frequency_count;
    struct gww_scan_ssid ssids[GWW_SCAN_SSID_MAX];
    uint8_t bssids[GWW_SCAN_BSSID_MAX][6];uint16_t frequencies[GWW_SCAN_FREQ_MAX];
};
enum gww_error { GWW_OK,GWW_ARGUMENT,GWW_FRAME,GWW_CREDITS,GWW_TRANSPORT,GWW_TIMEOUT,GWW_STATE,GWW_FIRMWARE,GWW_BUSY };
enum gww_rx_7001_mode { GWW_7001_NORMAL=0u,GWW_7001_HDR_ONLY=1u,GWW_7001_CAP500=2u };
enum gww_7001_step {
    GWW_7001_STEP_TLV44_OK=1u,GWW_7001_STEP_TLV17_OK=2u,GWW_7001_STEP_HDR=3u,
    GWW_7001_STEP_FRAME16=4u,GWW_7001_STEP_BCN_IN=5u,GWW_7001_STEP_BCN_OUT=6u,
    GWW_7001_STEP_LOG_OUT=7u,GWW_7001_STEP_EVT_IN=8u,GWW_7001_STEP_EVT_OUT=9u,
    GWW_7001_STEP_SKIP_HDR=10u,GWW_7001_STEP_SKIP_CAP=11u
};
struct gww_bss { uint8_t bssid[6],ssid[32],ssid_len,rates[16],rate_count;
    uint16_t frequency,beacon,capability,ie_bytes;int16_t rssi,noise;uint64_t timestamp;
    uint8_t ie[GWW_IE_MAX]; };
struct gww_io {
    void *context;int (*send)(void *,unsigned,const void *,size_t); /* 0 sent, 2 retry, other failure */
    int (*pump)(void *,unsigned);uint64_t (*now_ms)(void *);
    void (*scan_done)(void *,unsigned,uint32_t);
};
struct gww_scan_ev_log { uint32_t event,reason,freq,req_id,scan_id,vdev_id; };
struct gww_mgmt_rx_log { uint32_t len,status,freq,chan,snr,fc,bss; int32_t rssi; };
struct gww_state {
    unsigned error,htc_ready,connecting,endpoint,credits,credit_total,credit_alloc,credit_size,max_endpoints,max_message,ctrl_seq,seq;
    unsigned service_ready,fw_ready,initializing,vdev,chains,bss_count,scanning,scan_started,scan_status;
    unsigned scan_cancel_pending,scan_failure,scan_reg_generation;
    uint32_t scan_id,last_event;uint64_t scan_deadline;uint8_t mac[6],tx[GWW_MAX_FRAME];
    struct gww_scan_request scan_request;
    uint32_t services[16];unsigned services_valid,service_ext,service_ext2;
    uint32_t fw_abi[6],max_frag_entry,init_flag1,init_flags2;
    unsigned hw_mode,peer_metadata_ver,mem_req_count,mem_alloc_count;
    uint64_t mem_total_bytes;
    struct gww_mem_req mem_reqs[GWW_MEM_REQS_MAX];
    /* WCN7850 exposes one logical pdev (0), even when firmware advertises
     * multiple physical radios. Keep physical IDs separate from WMI pdev. */
    unsigned hw_valid,pdev,pmac,fw_pdev,phy,num_phy,max_bssid_indicator,bands,tx_chain_mask,rx_chain_mask;
    struct gwreg_state regulatory;
    void *event_context;void (*event)(void *,unsigned,const uint8_t *,size_t);
    void *event_trace_context;void (*event_trace)(void *,unsigned,size_t);
    void *event_7001_trace_context;
    void (*event_7001_trace)(void *,unsigned,unsigned,unsigned,unsigned,unsigned,int,unsigned,const uint8_t *,unsigned);
    unsigned rx_7001_mode;
    void *service_context;
    int (*connect_services)(void *);
    int (*htc_control)(void *,const uint8_t *,size_t);
    int (*htc_data)(void *,unsigned,const uint8_t *,size_t);
    void *mem_context;
    int (*mem_alloc)(void *,size_t,uint64_t *,void **);
    void (*mem_clean)(void *,const void *,size_t);
    unsigned scan_events,last_scan_event,last_scan_reason,scan_event_mismatches;
    unsigned chan_list_generation,chan_list_count,chan_list_active,chan_list_5g_11a_only;
    unsigned scan_ev_log_count;
    struct gww_scan_ev_log scan_ev_log[GWW_SCAN_EV_LOG_MAX];
    unsigned mgmt_rx_log_count;
    struct gww_mgmt_rx_log mgmt_rx_log[GWW_MGMT_RX_LOG_MAX];
    unsigned mgmt_rx_events,mgmt_rx_beacons,mgmt_rx_drops,mgmt_rx_drop_reason;
    unsigned mgmt_rx_last_len,mgmt_rx_last_freq,mgmt_rx_last_chan,mgmt_rx_last_snr,mgmt_rx_last_status,mgmt_rx_last_fc;
    int mgmt_rx_last_rssi;
    unsigned first_scan_ev_seen,first_mgmt_rx_seen;
    struct gww_scan_ev_log first_scan_ev;
    unsigned first_mgmt_rx_len,first_mgmt_rx_status,first_mgmt_rx_freq,first_mgmt_rx_chan,first_mgmt_rx_snr,first_mgmt_rx_fc,first_mgmt_rx_bss;
    int first_mgmt_rx_rssi;
    unsigned fail_event,fail_code,fail_len,fail_tag,fail_tlv_len,fail_reason;
    struct gww_bss bss[GWW_BSS_MAX];
};
static inline int gww_service(const struct gww_state *s,unsigned bit) {
    return s && s->services_valid && bit<512 && (s->services[bit/32]&(1u<<(bit%32)))!=0;
}
static inline int gww_fail_at(struct gww_state *s,unsigned e,unsigned event,unsigned len,unsigned tag,unsigned tlv_len,unsigned reason) {
    if(!s->error){s->error=e;s->fail_event=event;s->fail_code=e;s->fail_len=len;s->fail_tag=tag;s->fail_tlv_len=tlv_len;s->fail_reason=reason;}
    return (int)s->error;
}
static inline int gww_fail(struct gww_state *s,unsigned e){return gww_fail_at(s,e,s->last_event,0,0,0,0);}
static inline void gww_tlv(void *p,unsigned tag,unsigned bytes){gwq_w32(p,(uint32_t)tag<<16|bytes);}
static inline const uint8_t *gww_field(const uint8_t *p,size_t n,unsigned wanted,size_t *size) {
    const uint8_t *found=NULL;*size=0;
    while(n){if(n<4)return NULL;unsigned z=gwq_u16(p),tag=gwq_u16(p+2);if(z>n-4)return NULL;
        if(tag==wanted){if(found)return NULL;found=p+4;*size=z;}p+=4+z;n-=4+z;}
    return found;
}
/* Tolerant TLV lookup for untrusted over-the-air events such as WMI_MGMT_RX_EVENTID:
 * ignores unknown/optional trailing TLVs and duplicate tags (keeping the first
 * complete occurrence) and stops gracefully on truncated trailing headers. */
static inline const uint8_t *gww_first_tlv_lenient(const uint8_t *p,size_t n,unsigned wanted,size_t *size,
    unsigned *bad_tag,unsigned *bad_len,unsigned *stream_err) {
    const uint8_t *found=NULL;*size=0;
    if(bad_tag)*bad_tag=0;if(bad_len)*bad_len=0;if(stream_err)*stream_err=0;
    while(n) {
        if(n<4){if(stream_err)*stream_err=1;if(bad_len)*bad_len=(unsigned)n;break;}
        unsigned z=gwq_u16(p),tag=gwq_u16(p+2);
        if(z>n-4){if(stream_err)*stream_err=2;if(bad_tag)*bad_tag=tag;if(bad_len)*bad_len=z;break;}
        if(tag==wanted && !found){found=p+4;*size=z;}
        p+=4+z;n-=4+z;
    }
    return found;
}
/* Some WMI events carry multiple TLVs of the same generic array tag (such as
 * WMI_MGMT_RX_EVENTID with bufp, bpcc_bufp and ie_data as ARRAY_BYTE).
 * Validate the entire outer TLV stream and return the first matching entry. */
static inline const uint8_t *gww_first_field(const uint8_t *p,size_t n,unsigned wanted,size_t *size) {
    const uint8_t *found=NULL;*size=0;
    while(n){if(n<4)return NULL;unsigned z=gwq_u16(p),tag=gwq_u16(p+2);if(z>n-4)return NULL;
        if(tag==wanted && !found){found=p+4;*size=z;}p+=4+z;n-=4+z;}
    return found;
}
/* ARRAY_STRUCT may occur repeatedly. Validate the entire outer stream before
 * choosing its indexed occurrence, just as the Linux TLV iterator does. */
static inline const uint8_t *gww_array(const uint8_t *p,size_t n,unsigned index,size_t *size) {
    const uint8_t *found=NULL;*size=0;
    while(n){if(n<4)return NULL;unsigned z=gwq_u16(p),tag=gwq_u16(p+2);if(z>n-4)return NULL;
        if(tag==18 && !index--){found=p+4;*size=z;}p+=4+z;n-=4+z;}
    return found;
}
static inline int gww_hardware(struct gww_state *s,const uint8_t *p,size_t n) {
    size_t z=0;const uint8_t *v=gww_field(p,n,428,&z);
    if(!v || z<76 || s->service_ext)return gww_fail(s,GWW_FRAME);
    unsigned max_bssid_indicator=gwq_u32(v+28);
    v=gww_field(p,n,530,&z);if(!v || z<8)return gww_fail(s,GWW_FRAME);
    unsigned modes=gwq_u32(v),single=0,has_mode=0,chosen_mode=0,count=0;
    /* WCN7850/kiwi firmware advertises >6 hw modes (DBS/SBS/EMLSR/AUX). */
    if(!modes || modes>32)return gww_fail(s,GWW_FIRMWARE);
    const uint8_t *a=gww_array(p,n,0,&z);if(!a)return gww_fail(s,GWW_FRAME);
    while(z){if(z<16 || gwq_u16(a)<12 || gwq_u16(a)>z-4 || gwq_u16(a+2)!=529)return gww_fail(s,GWW_FRAME);
        unsigned mode_id=gwq_u32(a+4),phy_map=gwq_u32(a+8);
        if(!mode_id){if(single++ || !(phy_map&1))return gww_fail(s,GWW_FIRMWARE);chosen_mode=0;has_mode=1;}
        else if(!has_mode && (phy_map&1)){chosen_mode=mode_id;has_mode=1;}
        count++;unsigned used=4+gwq_u16(a);a+=used;z-=used;}
    if(count!=modes || !has_mode)return gww_fail(s,GWW_FIRMWARE);
    v=gww_field(p,n,532,&z);if(!v || z<4 || !gwq_u32(v) || gwq_u32(v)>8)return gww_fail(s,GWW_FRAME);
    unsigned num_phy=gwq_u32(v);
    a=gww_array(p,n,1,&z);if(!a)return gww_fail(s,GWW_FRAME);unsigned found=0;
    while(z){if(z<4 || gwq_u16(a)<212 || gwq_u16(a)>z-4 || gwq_u16(a+2)!=528)return gww_fail(s,GWW_FRAME);
        v=a+4;
        if(gwq_u32(v)==chosen_mode && !gwq_u32(v+8)) {
            if(found++ || gwq_u32(v+196)>3)return gww_fail(s,GWW_FIRMWARE);
            unsigned bands=gwq_u32(v+16),fw_pdev=gwq_u32(v+4)&0xffff;
            unsigned tx=gwq_u32(v+((bands&1)?48:80)),rx=gwq_u32(v+((bands&1)?52:84));
            if(!(bands&3) || !fw_pdev || fw_pdev>4 || !tx || !rx || tx>15 || rx>15)return gww_fail(s,GWW_FIRMWARE);
            s->fw_pdev=fw_pdev;s->phy=0;s->bands=bands;s->tx_chain_mask=tx;s->rx_chain_mask=rx;
            /* ath12k_wmi_ext_soc_hal_reg_caps_parse + single_pdev_only;
             * WCN7850 hw_ops maps host radio index 0 to lmac 0. */
            s->pdev=0;s->pmac=0;
        }
        unsigned used=4+gwq_u16(a);a+=used;z-=used;
    }
    if(!found)return gww_fail(s,GWW_FIRMWARE);
    s->hw_mode=chosen_mode;s->num_phy=num_phy;s->max_bssid_indicator=max_bssid_indicator;s->hw_valid=1;s->service_ext=1;return GWW_OK;
}
static inline unsigned gww_channel(unsigned frequency) {
    if(frequency>=2412&&frequency<=2472&&(frequency-2412)%5==0)return 1+(frequency-2412)/5;
    if(frequency>=5180&&frequency<=5825&&(frequency-5000)%5==0)return (frequency-5000)/5;
    return 0;
}
static inline void gww_complete(struct gww_state *s,const struct gww_io *io,unsigned status) {
    if(!s->scanning)return;s->scanning=0;s->scan_cancel_pending=0;s->scan_status=s->scan_failure?s->scan_failure:status;
    if(io->scan_done)io->scan_done(io->context,s->scan_status,s->scan_id);
}
/* Wire pointers may alias kIOMapInhibitCache DMA buffers; keep byte loops
 * volatile so ARM64 cannot widen them into unaligned multi-byte loads. */
static inline int gww_same_vbytes(const volatile uint8_t *a,const volatile uint8_t *b,size_t n) {
    for(size_t i=0;i<n;i++)if(a[i]!=b[i])return 0;return 1;
}
static inline int gww_same_bytes(const uint8_t *a,const uint8_t *b,size_t n) {
    return gww_same_vbytes(a,b,n);
}
static inline int gww_scan_match_v(const struct gww_scan_request *q,unsigned frequency,
    const volatile uint8_t bssid[6],const volatile uint8_t *ssid,unsigned length) {
    unsigned match=0;for(unsigned i=0;i<q->frequency_count;i++)match|=q->frequencies[i]==frequency;
    if(!match)return 0;
    static const uint8_t broadcast[6]={255,255,255,255,255,255};
    match=!q->bssid_count;
    for(unsigned i=0;i<q->bssid_count;i++)match|=gww_same_vbytes(q->bssids[i],broadcast,6)||gww_same_vbytes(q->bssids[i],bssid,6);
    if(!match)return 0;match=!q->ssid_count;
    for(unsigned i=0;i<q->ssid_count;i++)match|=!q->ssids[i].length ||
        (q->ssids[i].length==length && gww_same_vbytes(q->ssids[i].bytes,ssid,length));
    return match!=0;
}
static inline int gww_scan_match(const struct gww_scan_request *q,unsigned frequency,
    const uint8_t bssid[6],const uint8_t *ssid,unsigned length) {
    return gww_scan_match_v(q,frequency,bssid,ssid,length);
}
/* Over-the-air frames are untrusted: bad IE chains cannot partially replace
 * a previously valid BSS. Hidden SSIDs remain hidden until really observed. */
static inline void gww_beacon(struct gww_state *s,const struct gww_io *io,const uint8_t *frame,size_t n,unsigned freq,int rssi) {
    if(!s->scanning || !frame || !n)return;
    const volatile uint8_t *f=(const volatile uint8_t *)frame;
    unsigned is_bcn=f[0]==0x80 || f[0]==0x50;
    if(!is_bcn)return;
    s->mgmt_rx_beacons++;
    if(n<36 || n>GWW_MAX_FRAME){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=1;return;}
    if(!gww_channel(freq)){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=2;return;}
    if((f[1]&0x40) || (f[16]&1)){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=3;return;}
    unsigned nonzero=0;for(unsigned i=16;i<22;i++)nonzero|=f[i];
    if(!nonzero){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=3;return;}
    unsigned ssid_seen=0,ssid_len=0,rate_count=0,ie_capped=0,sec_past_cap=0;
    size_t ie_keep=0;
    const volatile uint8_t *ssid=NULL;uint8_t rates[16]={0};
    for(size_t off=36;off<n;) {
        if(n-off<2 || f[off+1]>n-off-2){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=4;return;}
        unsigned id=f[off],z=f[off+1];const volatile uint8_t *v=f+off+2;
        if(id==0){if(ssid_seen++ || z>32){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=4;return;}ssid_len=z;ssid=v;}
        if(id==1 || id==50)for(unsigned i=0;i<z && rate_count<16;i++)rates[rate_count++]=v[i];
        size_t next_off=off+2+z;
        if(!ie_capped && next_off-36<=GWW_IE_MAX)ie_keep=next_off-36;
        else {
            ie_capped=1;
            /* Never silently hide RSN/WPA security IEs past the 1024 B storage cap. */
            if(id==48 || (id==221 && z>=4 && v[0]==0 && v[1]==0x50 && v[2]==0xf2 && v[3]==1))sec_past_cap=1;
        }
        off=next_off;
    }
    if(sec_past_cap){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=1;return;}
    /* APs hide the name with either a zero-length or a zero-filled SSID IE.
     * Keep the original IE bytes, but never let either form overwrite an
     * actually observed name or satisfy a directed-name filter. */
    unsigned named=0;for(unsigned i=0;i<ssid_len;i++)named|=ssid[i];
    if(!named)ssid_len=0;
    if(!ssid_seen || !gww_scan_match_v(&s->scan_request,freq,f+16,ssid,ssid_len)){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=5;return;}
    unsigned index=s->bss_count;
    for(unsigned i=0;i<s->bss_count;i++) {unsigned same=1;for(unsigned j=0;j<6;j++)same&=s->bss[i].bssid[j]==f[16+j];
        if(same && s->bss[i].frequency==freq){index=i;break;} }
    if(index==GWW_BSS_MAX){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=6;return;}
    if(index==s->bss_count)s->bss_count++;
    struct gww_bss *b=&s->bss[index];
    /* Retain the complete actually observed named response during this scan.
     * Mixing its SSID with a later hidden beacon's IE chain creates a BSS
     * snapshot that never existed on air. The next scan clears the cache. */
    if(!ssid_len && b->ssid_len)return;
    gwq_copy(b->bssid,frame+16,6);
    if(ssid_len || !b->ssid_len){b->ssid_len=(uint8_t)ssid_len;for(unsigned i=0;i<32;i++)b->ssid[i]=i<ssid_len?ssid[i]:0;}
    b->rate_count=(uint8_t)rate_count;gwq_copy(b->rates,rates,16);b->frequency=(uint16_t)freq;
    b->beacon=gwq_u16(frame+32);b->capability=gwq_u16(frame+34);b->rssi=(int16_t)(rssi<=0&&rssi>=-127?rssi:-127);
    b->noise=-127; /* No noise-floor measurement in this management event. */
    b->timestamp=io->now_ms(io->context);b->ie_bytes=(uint16_t)ie_keep;gwq_copy(b->ie,frame+36,ie_keep);
}
static inline int gww_wmi_receive(struct gww_state *s,const struct gww_io *io,const uint8_t *p,size_t n) {
    if(n<4)return gww_fail_at(s,GWW_FRAME,0,(unsigned)n,0,0,1);
    unsigned event=gwq_u32(p)&0xffffff;s->last_event=event;p+=4;n-=4;
    if(s->event_trace)s->event_trace(s->event_trace_context,event,n);
    size_t z;const uint8_t *v;
    if(event==1) {
        v=gww_field(p,n,32,&z); /* WMI_SERVICE_READY_EVENT */
        if(!v || z<76 || s->service_ready)return gww_fail(s,GWW_FRAME);
        for(unsigned i=0;i<6;i++)s->fw_abi[i]=gwq_u32(v+4+4*i);
        s->max_frag_entry=gwq_u32(v+32);
        s->chains=gwq_u32(v+36);
        if(!s->chains || s->chains>4)return gww_fail(s,GWW_FIRMWARE);
        if(s->chains>2)s->chains=2;
        unsigned mem_reqs=gwq_u32(v+72);
        if(mem_reqs>GWW_MEM_REQS_MAX)return gww_fail(s,GWW_FIRMWARE);
        s->mem_req_count=mem_reqs;
        if(mem_reqs) {
            const uint8_t *ma=gww_array(p,n,0,&z);if(!ma)return gww_fail(s,GWW_FRAME);
            unsigned parsed=0;
            while(z) {
                if(z<20 || gwq_u16(ma)<16 || gwq_u16(ma)>z-4 || gwq_u16(ma+2)!=34 || parsed>=mem_reqs)
                    return gww_fail(s,GWW_FRAME);
                struct gww_mem_req *m=&s->mem_reqs[parsed];
                m->req_id=gwq_u32(ma+4);m->unit_size=gwq_u32(ma+8);
                m->num_unit_info=gwq_u32(ma+12);m->num_units=gwq_u32(ma+16);
                m->bytes=0;m->iova=0;
                if(!m->unit_size)return gww_fail(s,GWW_FIRMWARE);
                for(unsigned j=0;j<parsed;j++)if(s->mem_reqs[j].req_id==m->req_id)return gww_fail(s,GWW_FIRMWARE);
                parsed++;unsigned used=4+gwq_u16(ma);ma+=used;z-=used;
            }
            if(parsed!=mem_reqs)return gww_fail(s,GWW_FRAME);
        }
        /* Linux v6.12 ath12k_wmi_service_bitmap_copy: only the low four
         * bits of each 32-bit service word are meaningful. The first
         * ARRAY_UINT32 is the legacy 128-service map, not a linear bitmap. */
        const uint8_t *at=p;size_t left=n;
        while(left) {
            unsigned bytes=gwq_u16(at),tag=gwq_u16(at+2);
            if(tag==16) {
                if(bytes<128)return gww_fail(s,GWW_FRAME);
                for(unsigned i=0;i<4;i++)s->services[i]=0;
                for(unsigned i=0;i<128;i++)if(gwq_u32(at+4+4*(i/4))&(1u<<(i%4)))s->services[i/32]|=1u<<(i%32);
                s->services_valid=1;break;
            }
            at+=4+bytes;left-=4+bytes;
        }
        if(!s->services_valid)return gww_fail(s,GWW_FRAME);
        s->service_ready=1;
    } else if(event==3) {
        v=gww_field(p,n,559,&z);if(!v || z<20 || gwq_u32(v)!=128)return gww_fail(s,GWW_FRAME);
        for(unsigned i=0;i<4;i++)s->services[i+4]=gwq_u32(v+4+4*i);
        v=gww_field(p,n,16,&z);
        if(v){if((z&3) || z<16)return gww_fail(s,GWW_FRAME);
            for(unsigned i=0;i<8 && i*4<z;i++)s->services[i+8]=gwq_u32(v+4*i);}
    } else if(event==0x4009) {
        if(!s->service_ready || gww_hardware(s,p,n))return gww_fail(s,GWW_FIRMWARE);
    } else if(event==0x4022) {
        v=gww_field(p,n,820,&z);
        if(!s->service_ext || s->service_ext2 || !v || z<32)return gww_fail(s,GWW_FRAME);
        s->peer_metadata_ver=gwq_u32(v+28)&3u;
        s->service_ext2=1;
    } else if(event==2) {
        v=gww_field(p,n,35,&z);
        if(!v || z<36 || !s->initializing || gwq_u32(v+32))return gww_fail(s,GWW_FIRMWARE);
        if(((const volatile uint8_t *)v)[24]&1)return gww_fail(s,GWW_FIRMWARE);s->fw_ready=1;
    } else if(event==0x3001) {
        unsigned bad_tag=0,bad_len=0,stream_err=0;
        v=gww_field(p,n,36,&z);
        if(!v || z<28){
            (void)gww_first_tlv_lenient(p,n,36,&z,&bad_tag,&bad_len,&stream_err);
            return gww_fail_at(s,GWW_FRAME,event,(unsigned)n,bad_tag?bad_tag:36u,bad_len?bad_len:(unsigned)z,stream_err?stream_err:2u);
        }
        unsigned kind=gwq_u32(v),reason=gwq_u32(v+4),ev_freq=gwq_u32(v+8),ev_req=gwq_u32(v+12),ev_id=gwq_u32(v+16),ev_vdev=gwq_u32(v+20);
        if(!s->scanning)return 0;
        s->scan_events++;s->last_scan_event=kind;s->last_scan_reason=reason;
        if(!s->first_scan_ev_seen) {
            s->first_scan_ev_seen=1;
            s->first_scan_ev.event=kind;s->first_scan_ev.reason=reason;
            s->first_scan_ev.freq=ev_freq;s->first_scan_ev.req_id=ev_req;
            s->first_scan_ev.scan_id=ev_id;s->first_scan_ev.vdev_id=ev_vdev;
        }
        if(s->scan_ev_log_count<GWW_SCAN_EV_LOG_MAX) {
            struct gww_scan_ev_log *le=&s->scan_ev_log[s->scan_ev_log_count++];
            le->event=kind;le->reason=reason;le->freq=ev_freq;le->req_id=ev_req;le->scan_id=ev_id;le->vdev_id=ev_vdev;
        }
        if(ev_id!=s->scan_id || ev_req!=0xa001 || ev_vdev!=0){s->scan_event_mismatches++;return 0;}
        /* wmi_scan_event_type is a single enum value, not a received mask.
         * ath12k_scan_event keeps PREEMPTED/RESTARTED alive: firmware still
         * owns that scan and may resume it. A normal COMPLETED before STARTED
         * is also not proof of quiescence (firmware state-machine recovery).
         * Do not allow malformed reason arithmetic to wrap into success. */
        if(kind==1 && !s->scan_cancel_pending)s->scan_started=1;
        else if(kind==2 && (s->scan_started || s->scan_cancel_pending))
            gww_complete(s,io,!reason?GWW_OK:reason==3?GWW_TIMEOUT:GWW_FIRMWARE);
        else if(kind==16 || (kind==64 && !s->scan_started))gww_complete(s,io,GWW_FIRMWARE);
    } else if(event==0x7001) {
        /* Over-the-air management frames may carry optional/unknown trailing TLVs
         * or be truncated. Never latch fatal GWW_FRAME and tear down en0 for a
         * single unexpected management frame: drop it and record diagnostics. */
        unsigned bad_tag=0,bad_len=0,stream_err=0;
        v=gww_first_tlv_lenient(p,n,44,&z,&bad_tag,&bad_len,&stream_err);
        if(!v || z<68) {
            s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=8u;
            if(!s->fail_reason){s->fail_event=event;s->fail_len=(unsigned)n;s->fail_tag=bad_tag?bad_tag:44u;s->fail_tlv_len=bad_len?bad_len:(unsigned)z;s->fail_reason=stream_err?10u:8u;}
            return 0;
        }
        if(s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_TLV44_OK,(unsigned)n,(unsigned)z,bad_tag,stream_err,0,0u,NULL,0u);
        unsigned chan=gwq_u32(v),snr=gwq_u32(v+4),len=gwq_u32(v+16),status=gwq_u32(v+20),freq=gwq_u32(v+64);
        int rssi=(int32_t)gwq_u32(v+44);
        /* Match Linux v6.12 ath12k_mgmt_rx_event: derive 2.4/5 GHz frequency
         * from channel when chan_freq is omitted, and fall back to snr + (-95)
         * when firmware leaves ev->rssi non-negative. */
        if(!freq) {
            if(chan>=1 && chan<=13)freq=2407u+chan*5u;
            else if(chan>=36 && chan<=165)freq=5000u+chan*5u;
        }
        if(rssi>=0 && snr>0 && snr<=95)rssi=(int)snr-95;
        const uint8_t *bytes=gww_first_tlv_lenient(p,n,17,&z,&bad_tag,&bad_len,&stream_err);
        if(!bytes || len>z) {
            s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=9u;
            if(!s->fail_reason){s->fail_event=event;s->fail_len=(unsigned)n;s->fail_tag=bad_tag?bad_tag:17u;s->fail_tlv_len=len>z?len:(bad_len?bad_len:(unsigned)z);s->fail_reason=stream_err?10u:9u;}
            return 0;
        }
        if(s->event_7001_trace) {
            uint8_t fhead[16]={0};
            unsigned hex_n=len<16u?len:16u;
            const volatile uint8_t *vb=(const volatile uint8_t *)bytes;
            for(unsigned i=0;i<hex_n;i++)fhead[i]=vb[i];
            s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_TLV17_OK,(unsigned)n,(unsigned)z,len,stream_err,0,0u,NULL,0u);
            s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_HDR,chan,snr,len,status,rssi,freq,NULL,0u);
            s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_FRAME16,0u,0u,0u,0u,0,0u,fhead,hex_n);
        }
        /* A/B diagnostic isolation modes: return before gww_beacon/gwt_event. */
        if(s->rx_7001_mode==GWW_7001_HDR_ONLY) {
            if(s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_SKIP_HDR,(unsigned)n,len,0u,0u,0,0u,NULL,0u);
            return 0;
        }
        if(s->rx_7001_mode==GWW_7001_CAP500 && n>=500u) {
            if(s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_SKIP_CAP,(unsigned)n,len,0u,0u,0,0u,NULL,0u);
            return 0;
        }
        unsigned fc=len?((const volatile uint8_t *)bytes)[0]:0u;
        if(s->scanning) {
            s->mgmt_rx_events++;s->mgmt_rx_last_len=len;s->mgmt_rx_last_freq=freq;
            s->mgmt_rx_last_chan=chan;s->mgmt_rx_last_snr=snr;s->mgmt_rx_last_rssi=rssi;
            s->mgmt_rx_last_status=status;s->mgmt_rx_last_fc=fc;
        }
        if(s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_BCN_IN,status,s->mgmt_rx_beacons,s->mgmt_rx_drops,s->bss_count,0,0u,NULL,0u);
        if(!status)gww_beacon(s,io,bytes,len,freq,rssi);
        else if(s->scanning && len && (fc==0x80 || fc==0x50)){s->mgmt_rx_drops++;s->mgmt_rx_drop_reason=7;}
        if(s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_BCN_OUT,status,s->mgmt_rx_beacons,s->mgmt_rx_drops,s->bss_count,0,0u,NULL,0u);
        if(s->scanning && !s->first_mgmt_rx_seen) {
            s->first_mgmt_rx_seen=1;s->first_mgmt_rx_len=len;s->first_mgmt_rx_status=status;
            s->first_mgmt_rx_freq=freq;s->first_mgmt_rx_chan=chan;s->first_mgmt_rx_snr=snr;
            s->first_mgmt_rx_rssi=rssi;s->first_mgmt_rx_fc=fc;s->first_mgmt_rx_bss=s->bss_count;
        }
        if(s->scanning && s->mgmt_rx_log_count<GWW_MGMT_RX_LOG_MAX) {
            struct gww_mgmt_rx_log *ml=&s->mgmt_rx_log[s->mgmt_rx_log_count++];
            ml->len=len;ml->status=status;ml->freq=freq;ml->chan=chan;ml->snr=snr;
            ml->rssi=rssi;ml->fc=fc;ml->bss=s->bss_count;
        }
        if(s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_LOG_OUT,s->mgmt_rx_log_count,s->bss_count,fc,(unsigned)n,0,0u,NULL,0u);
    }
    if(event==0x3a001 || event==0x3a003)(void)gwreg_receive(&s->regulatory,event,p,n);
    if(event==0x7001 && s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_EVT_IN,(unsigned)n,s->event?1u:0u,0u,0u,0,0u,NULL,0u);
    if(s->event)s->event(s->event_context,event,p,n);
    if(event==0x7001 && s->event_7001_trace)s->event_7001_trace(s->event_7001_trace_context,GWW_7001_STEP_EVT_OUT,(unsigned)n,s->event?1u:0u,0u,0u,0,0u,NULL,0u);
    return 0;
}
static inline int gww_receive(struct gww_state *s,const struct gww_io *io,unsigned pipe,const void *v,size_t n) {
    const uint8_t *p=(const uint8_t *)v;
    const volatile uint8_t *vp=(const volatile uint8_t *)v;
    size_t max_frame=pipe==1?2048u:GWW_MAX_FRAME;
    if(!s || !io || !io->now_ms || !p || n<8 || n>max_frame || (pipe!=1&&pipe!=2))return GWW_ARGUMENT;
    if(s->error)return (int)s->error;
    unsigned endpoint=vp[0],flags=vp[1],len=gwq_u16(p+2),trailer=vp[4];
    if(len>n-8 || (flags&0xf0))return gww_fail_at(s,GWW_FRAME,0xfff000u|endpoint,(unsigned)n,flags,len,11u);
    p+=8;vp+=8;
    if(flags&2) {
        if(trailer<4 || trailer>len)return gww_fail_at(s,GWW_FRAME,0xfff000u|endpoint,len,flags,trailer,12u);
        const volatile uint8_t *t=vp+len-trailer;size_t left=trailer;
        while(left) {
            if(left<4 || t[1]>left-4)return gww_fail_at(s,GWW_FRAME,0xfff000u|endpoint,(unsigned)left,t[0],left>=2?t[1]:0u,13u);
            if(t[0]==1) {
                if(t[1]%4)return gww_fail_at(s,GWW_FRAME,0xfff000u|endpoint,(unsigned)left,t[0],t[1],14u);
                for(unsigned i=4;i<4u+t[1];i+=4)if(t[i]==s->endpoint && s->endpoint) {
                    /* Match Linux ath12k_htc_process_credit_report and OnePlus
                     * qca-wifi-host-cmn htc_process_credit_rpt: firmware may
                     * report credits exceeding initial credit_total (e.g. on
                     * SETUP_COMPLETE_EX); guard only against 8-bit overflow. */
                    if(s->credits>255u || t[i+1]>255u-s->credits)return gww_fail_at(s,GWW_CREDITS,0xfff100u|endpoint,s->credits,t[i],t[i+1],15u);
                    s->credits+=t[i+1];
                }
            }
            unsigned used=t[1]+4;left-=used;t+=used;
        }
        len-=trailer;
    }
    if(!len)return 0;
    if(!endpoint) {
        if(len<8)return gww_fail(s,GWW_FRAME);unsigned msg=gwq_u16(p);
        if(msg==1) {
            if(s->htc_ready)return gww_fail(s,GWW_STATE);
            s->credit_total=gwq_u16(p+2);s->credit_size=gwq_u16(p+4);s->max_endpoints=vp[6];
            /* Match Linux ath12k_htc_wait_target and OnePlus htc_wait_target:
             * only zero credit_count or credit_size is invalid. WCN7850/kiwi
             * firmware can advertise credit_size > 2048 (e.g. 2184) and does
             * not require MaxEndpoints >= 2 on PCIe. Clamp 8-bit RECV_ALLOC. */
            if(!s->credit_total || !s->credit_size)return gww_fail(s,GWW_CREDITS);
            s->credit_alloc=s->credit_total>255u?255u:s->credit_total;
            s->credits=s->credit_alloc;s->htc_ready=1;
        } else if(msg==3) {
            if(len<12)return gww_fail(s,GWW_FRAME);
            if(gwq_u16(p+2)!=0x100) {
                if(s->htc_control && s->htc_control(s->service_context,p,len))return gww_fail(s,GWW_TRANSPORT);
                return 0;
            }
            if(!s->connecting || vp[4] || !vp[5] || vp[5]>8)return gww_fail(s,GWW_FIRMWARE);
            s->endpoint=vp[5];s->max_message=gwq_u16(p+6);s->connecting=0;
            if(s->max_message<512)return gww_fail(s,GWW_FIRMWARE);
        }
        return 0;
    }
    if(endpoint!=s->endpoint) {
        if(s->htc_data && s->htc_data(s->service_context,endpoint,p,len))return gww_fail(s,GWW_TRANSPORT);
        return 0;
    }
    return gww_wmi_receive(s,io,p,len);
}
static inline int gww_send(struct gww_state *s,const struct gww_io *io,unsigned endpoint,const void *payload,size_t n) {
    if(s->error)return (int)s->error;
    if(!io->send || !io->pump || n>sizeof(s->tx)-8 || (endpoint && (!s->credit_size || n>s->max_message)))return GWW_ARGUMENT;
    unsigned need=endpoint?(unsigned)((n+8+s->credit_size-1)/s->credit_size):0;
    for(unsigned i=0;need>s->credits && i<1000 && !s->error;i++)if(io->pump(io->context,1000))gww_fail(s,GWW_TRANSPORT);
    if(s->error)return (int)s->error;if(need>s->credits)return gww_fail(s,GWW_TIMEOUT);
    uint8_t *b=s->tx;b[0]=(uint8_t)endpoint;b[1]=endpoint?1:0;gwq_w16(b+2,(uint16_t)n);b[4]=0;
    b[5]=(uint8_t)(endpoint?s->seq++:s->ctrl_seq++);b[6]=b[7]=0;
    gwq_copy(b+8,payload,n);s->credits-=need;
    for(unsigned i=0;i<1000;i++) {
        int e=io->send(io->context,endpoint?3:0,b,n+8);if(!e)return 0;
        if(e!=2){s->credits+=need;return gww_fail(s,GWW_TRANSPORT);}
        if(io->pump(io->context,1000)){s->credits+=need;return gww_fail(s,GWW_TRANSPORT);}
        if(s->error)return (int)s->error;
    }
    s->credits+=need;return gww_fail(s,GWW_TIMEOUT);
}
static inline int gww_wait(struct gww_state *s,const struct gww_io *io,const unsigned *flag) {
    for(unsigned i=0;i<10000 && !*flag && !s->error;i++)if(io->pump(io->context,1000))gww_fail(s,GWW_TRANSPORT);
    if(s->error)return (int)s->error;return *flag?0:gww_fail(s,GWW_TIMEOUT);
}
/* Fulfill WMI_SERVICE_READY_EVENT wlan_host_mem_req entries from the host
 * DMA arena, matching OnePlus SM8650 extract_host_mem_req_tlv(). */
static inline int gww_alloc_mem_reqs(struct gww_state *s,unsigned num_vdevs,unsigned num_peers) {
    s->mem_alloc_count=0;s->mem_total_bytes=0;
    for(unsigned i=0;i<s->mem_req_count;i++) {
        struct gww_mem_req *m=&s->mem_reqs[i];
        unsigned units=m->num_units;
        if(m->num_unit_info&1u)units=num_vdevs;
        if(m->num_unit_info&6u)units=num_peers+1u; /* +1 for target self peer */
        if(!units)continue;
        uint64_t unit=((uint64_t)m->unit_size+3u)&~UINT64_C(3);
        if(!unit || unit>UINT64_C(0x1000000)/units)return gww_fail(s,GWW_FIRMWARE);
        size_t bytes=(size_t)(unit*units);
        if(!s->mem_alloc)return gww_fail(s,GWW_TRANSPORT);
        uint64_t iova=0;void *va=NULL;
        if(s->mem_alloc(s->mem_context,bytes,&iova,&va) || !va || !iova)return gww_fail(s,GWW_TRANSPORT);
        volatile uint8_t *b=(volatile uint8_t *)va;
        for(size_t j=0;j<bytes;j++)b[j]=0;
        if(s->mem_clean)s->mem_clean(s->mem_context,va,bytes);
        m->iova=iova;m->bytes=(uint32_t)bytes;
        s->mem_alloc_count++;s->mem_total_bytes+=bytes;
    }
    return 0;
}
static inline int gww_initialize(struct gww_state *s,const struct gww_io *io,const uint8_t mac[6]) {
    if(!s || !io || !mac || (mac[0]&1) || s->vdev)return GWW_ARGUMENT;
    unsigned nonzero=0;for(unsigned i=0;i<6;i++)nonzero|=mac[i];if(!nonzero)return GWW_ARGUMENT;
    if(gww_wait(s,io,&s->htc_ready))return (int)s->error;
    uint8_t cmd[1024]={0};gwq_w32(cmd,0x01000002);gwq_w32(cmd+4,s->credit_alloc<<8);s->connecting=1;
    if(gww_send(s,io,0,cmd,8) || gww_wait(s,io,&s->endpoint))return (int)s->error;
    if(s->connect_services && s->connect_services(s->service_context))return gww_fail(s,GWW_TRANSPORT);
    gwq_w32(cmd,5);gwq_w32(cmd+4,0);gwq_w32(cmd+8,0);
    if(gww_send(s,io,0,cmd,12) || gww_wait(s,io,&s->service_ready))return (int)s->error;
    if(gww_wait(s,io,&s->service_ext) || (gww_service(s,220) && gww_wait(s,io,&s->service_ext2)))return (int)s->error;
    if(gww_alloc_mem_reqs(s,4u,16u))return (int)s->error;
    for(unsigned i=0;i<sizeof(cmd);i++)cmd[i]=0;
    gwq_w32(cmd,1);gww_tlv(cmd+4,74,28);
    for(unsigned i=0;i<6;i++)gwq_w32(cmd+8+4*i,s->fw_abi[i]);
    gwq_w32(cmd+32,s->mem_alloc_count);
    /* Match OnePlus SM8650 kiwi_v2 amss20.bin WMITLV_TABLE_WMI_INIT_CMDID
     * (336-byte wmi_resource_config from qcacld-3.0 wma_main.c,
     * wlan_tgt_def_config.h, kiwi_v2_defconfig and wmi_unified_tlv.c:
     * keep-alive/DBS-scan/RNR/BSSID/OCB/TDLS/MLO/TWT counts, IPA disabled via
     * flag1 bit 30, RX_PEER_METADATA_VERSION in flags2 bits 5:4, and host
     * memory chunks). */
    uint8_t *c=cmd+36;gww_tlv(c,75,GWW_RESOURCE_CONFIG_BYTES-4u);
    static const struct { uint16_t off; uint32_t val; } cfg[]={
        {4,4},{8,16},{12,5},{16,5},{20,2},{24,64},{28,16},
        {40,100},{44,100},{48,100},{52,40},{56,1},{60,4},{64,4},{68,3},{72,8},
        {88,1024},{112,3},{116,1056},{120,10},{124,1},{128,8},{132,4},{136,32},
        {144,6},{152,1},{156,1},{164,1},{168,2},{172,2},
        {208,2048},{216,1},{220,7},{228,1},{240,32},{252,4},
        {280,16},{292,8},{296,2},{324,4},{328,2},{332,2}
    };
    for(unsigned i=0;i<sizeof(cfg)/sizeof(cfg[0]);i++)gwq_w32(c+cfg[i].off,cfg[i].val);
    if(s->max_frag_entry && s->max_frag_entry<10u)gwq_w32(c+120,s->max_frag_entry);
    gwq_w32(c+32,s->tx_chain_mask);gwq_w32(c+36,s->rx_chain_mask);
    /* OnePlus SM8650 target_if_set_twt_ap_pdev_count (WLAN_TWT_AP_PDEV_COUNT_NUM_PHY),
     * wma_set_default_tgt_config (WLAN_TWT_SAP_STA_COUNT=32 at offset 240), and
     * init_event_handler.c max_bssid_indicator echo at offset 256. */
    gwq_w32(c+236,s->num_phy?s->num_phy:1u);
    gwq_w32(c+256,s->max_bssid_indicator);
    /* WMI_RSRC_CFG_FLAG_IPA_DISABLE (BIT 30) | BSS_CHANNEL_INFO_64 (BIT 5). */
    uint32_t flag1=(1u<<30)|32u;
    /* OnePlus init_cmd_api.c: select V1_A_B (2) when service 365 is set,
     * else echo target_cap_flags bits 1:0 from SERVICE_READY_EXT2. */
    unsigned meta_ver=gww_service(s,365)?2u:(s->peer_metadata_ver&3u);
    uint32_t flags2=512u|((meta_ver&3u)<<4);
    uint32_t host_svc=(gww_service(s,281)?16u:0u)|2u;
    gwq_w32(c+176,flag1);gwq_w32(c+272,flags2);gwq_w32(c+276,host_svc);
    s->init_flag1=flag1;s->init_flags2=flags2;
    size_t off=36u+GWW_RESOURCE_CONFIG_BYTES;
    gww_tlv(cmd+off,18,s->mem_alloc_count*20u);off+=4;
    for(unsigned i=0;i<s->mem_req_count;i++) {
        const struct gww_mem_req *m=&s->mem_reqs[i];
        if(!m->bytes)continue;
        uint8_t *q=cmd+off;gww_tlv(q,76,16);
        gwq_w32(q+4,m->req_id);gwq_w32(q+8,(uint32_t)m->iova);gwq_w32(q+12,m->bytes);
        gwq_w32(q+16,gww_service(s,179)?(uint32_t)(m->iova>>32):0u);
        off+=20;
    }
    s->initializing=1;
    if(gww_send(s,io,s->endpoint,cmd,off) || gww_wait(s,io,&s->fw_ready))return (int)s->error;
    for(unsigned i=0;i<sizeof(cmd);i++)cmd[i]=0;
    gwq_w32(cmd,0x5001);gww_tlv(cmd+4,86,44);gwq_w32(cmd+12,2);gwq_copy(cmd+20,mac,6);
    gwq_w32(cmd+28,2);gwq_w32(cmd+32,s->pdev);gwq_w32(cmd+48,0xff);gww_tlv(cmd+52,18,32);
    for(unsigned i=0;i<2;i++){uint8_t *p=cmd+56+i*16;gww_tlv(p,411,12);gwq_w32(p+4,i);gwq_w32(p+8,s->chains);gwq_w32(p+12,s->chains);}
    if(gww_send(s,io,s->endpoint,cmd,88))return (int)s->error;
    /* ath12k_mac_update_vif_offload: INIT defaults to Native Wi-Fi, while
     * this datapath consumes Ethernet RX. Select the per-vdev offloads before
     * any association. TCL's explicit native bank still overrides TX for
     * EAPOL, as upstream's per-packet encapsulation selection does. */
    const unsigned encap_parameters[]={0x30,0x5b};
    for(unsigned i=0;i<2;i++) {
        for(unsigned j=0;j<20;j++)cmd[j]=0;
        gwq_w32(cmd,0x5008);gww_tlv(cmd+4,95,12);gwq_w32(cmd+12,encap_parameters[i]);gwq_w32(cmd+16,2);
        int error=gww_send(s,io,s->endpoint,cmd,20);if(error)return error;
    }
    gwq_copy(s->mac,mac,6);s->vdev=1;return 0;
}
/* Populate firmware's scanner channel table via WMI_SCAN_CHAN_LIST_CMDID
 * (0x3003) from the validated CN regulatory rules. Verified against Ace 5
 * WCN7850 kiwi_v2 amss20.bin (0x0198effc -> 0x0198f01c) and SM8650
 * wmi_unified_tlv.c: without this command firmware's support_chan count
 * stays 0 and WMI_START_SCAN_CMDID completes immediately with reason=7. */
static inline int gww_send_scan_chan_list(struct gww_state *s,const struct gww_io *io) {
    if(!s || !io || !s->fw_ready || !s->hw_valid || !s->regulatory.valid)return GWW_STATE;
    if(s->error)return (int)s->error;
    unsigned count=GWW_SCAN_CHANNELS;
    uint8_t cmd[4+16+4+GWW_SCAN_CHANNELS*28];
    for(size_t i=0;i<sizeof(cmd);i++)cmd[i]=0;
    gwq_w32(cmd,0x3003);
    gww_tlv(cmd+4,79,12); /* WMITLV_TAG_STRUC_wmi_scan_chan_list_cmd_fixed_param */
    gwq_w32(cmd+8,count);
    gwq_w32(cmd+12,0); /* flags: replace existing list; keep firmware default max_bw */
    gwq_w32(cmd+16,s->pdev);
    gww_tlv(cmd+20,18,count*28u); /* WMITLV_TAG_ARRAY_STRUC */
    unsigned active_count=0;
    for(unsigned i=0;i<count;i++) {
        unsigned freq=gww_scan_frequencies[i],power=0,gain=0;
        int tx_ok=gwreg_channel(&s->regulatory,freq,&power,&gain);
        unsigned info=(freq<3000u?1u:0u);
        if(freq<3000u)info|=(1u<<11)|(1u<<17); /* MODE_11G + HT + HE */
        else if(!s->chan_list_5g_11a_only)info|=(1u<<11)|(1u<<12)|(1u<<17); /* MODE_11A + HT + VHT + HE */
        unsigned reg_pwr=0,ant_max=0;
        if(tx_ok) {
            active_count++;
            reg_pwr=power/2u;if(reg_pwr>30u)reg_pwr=30u;
            ant_max=gain/2u;if(ant_max>255u)ant_max=255u;
        } else {
            info|=1u<<7; /* WMI_CHAN_FLAG_PASSIVE */
            for(unsigned r=0;r<s->regulatory.count && r<GWREG_RULES;r++) {
                const struct gwreg_rule *rule=&s->regulatory.rules[r];
                if(freq-10u>=rule->start && freq+10u<=rule->end && (rule->flags&8u)){info|=1u<<10;break;}
            }
        }
        uint8_t *ch=cmd+24+i*28u;
        gww_tlv(ch,80,24); /* WMITLV_TAG_STRUC_wmi_channel */
        gwq_w32(ch+4,freq);
        gwq_w32(ch+8,freq);
        gwq_w32(ch+12,0);
        gwq_w32(ch+16,info);
        gwq_w32(ch+20,((reg_pwr&0xffu)<<8)|((reg_pwr&0xffu)<<16));
        gwq_w32(ch+24,(ant_max&0xffu)|((reg_pwr&0xffu)<<8));
    }
    int error=gww_send(s,io,s->endpoint,cmd,sizeof(cmd));
    if(!error){s->chan_list_generation=s->regulatory.generation;s->chan_list_count=count;s->chan_list_active=active_count;}
    return error;
}
static inline int gww_set_scan_chan_list_mode(struct gww_state *s,const struct gww_io *io,unsigned mode_5g_11a_only) {
    if(!s || !io || mode_5g_11a_only>1u)return GWW_ARGUMENT;
    if(!s->fw_ready || !s->hw_valid || !s->regulatory.valid)return GWW_STATE;
    if(s->error)return (int)s->error;
    if(s->scanning)return GWW_BUSY;
    unsigned prev=s->chan_list_5g_11a_only;
    s->chan_list_5g_11a_only=mode_5g_11a_only;
    int error=gww_send_scan_chan_list(s,io);
    if(error)s->chan_list_5g_11a_only=prev;
    return error;
}
/* Request the configured country from firmware's OEM regulatory DB. A valid
 * legacy CN event is already sufficient; never invent fallback TX limits. */
static inline int gww_set_country_cn(struct gww_state *s,const struct gww_io *io) {
    if(!s || !io || !io->pump || !io->now_ms || !s->fw_ready || !s->hw_valid)return GWW_STATE;
    if(s->regulatory.valid)return s->chan_list_generation==s->regulatory.generation?GWW_OK:gww_send_scan_chan_list(s,io);
    if(!gww_service(s,117))return GWW_STATE;
    unsigned generation=s->regulatory.generation;
    /* A submitted country command grants no transmit permission. Wait for
     * this request's newly received, fully validated PHY0 CN rules. */
    s->regulatory.valid=0;
    uint8_t p[20]={0};gwq_w32(p,0x3a004);gww_tlv(p+4,647,12);
    gwq_w32(p+8,s->pdev);p[16]='C';p[17]='N';
    int error=gww_send(s,io,s->endpoint,p,sizeof(p));if(error)return error;
    uint64_t deadline=io->now_ms(io->context)+5000;
    for(unsigned i=0;i<5000 && !s->error;i++) {
        if(s->regulatory.generation!=generation) {
            if(s->regulatory.valid)return gww_send_scan_chan_list(s,io);
            if(s->regulatory.error)return gww_fail(s,GWW_FIRMWARE);
        }
        if(io->now_ms(io->context)>=deadline)break;
        if(io->pump(io->context,1000))return gww_fail(s,GWW_TRANSPORT);
    }
    if(s->error)return (int)s->error;
    return s->regulatory.valid && s->regulatory.generation!=generation?gww_send_scan_chan_list(s,io):gww_fail(s,GWW_TIMEOUT);
}
static inline int gww_scan_begin(struct gww_state *s,const struct gww_io *io,const struct gww_scan_request *request) {
    if(!s || !io || !request)return GWW_ARGUMENT;
    if(s->error || !s->vdev || !s->fw_ready || !io->now_ms)return GWW_STATE;if(s->scanning)return GWW_BUSY;
    if(request->active>1 || request->connected>1 || request->ssid_count>GWW_SCAN_SSID_MAX ||
       request->bssid_count>GWW_SCAN_BSSID_MAX || request->frequency_count>GWW_SCAN_FREQ_MAX ||
       (request->connected?!gww_channel(request->home_frequency):request->home_frequency!=0))return GWW_ARGUMENT;
    struct gww_scan_request q=*request;unsigned power=0,gain=0;
    if(q.connected && !gwreg_channel(&s->regulatory,q.home_frequency,&power,&gain))return GWW_STATE;
    for(unsigned i=0;i<q.ssid_count;i++) {
        if(q.ssids[i].length>32)return GWW_ARGUMENT;
        for(unsigned j=0;j<i;j++)if(q.ssids[i].length==q.ssids[j].length &&
            gww_same_bytes(q.ssids[i].bytes,q.ssids[j].bytes,q.ssids[i].length))return GWW_ARGUMENT;
    }
    static const uint8_t broadcast[6]={255,255,255,255,255,255};
    for(unsigned i=0;i<q.bssid_count;i++) {
        unsigned nz=0;for(unsigned j=0;j<6;j++)nz|=q.bssids[i][j];
        if(!nz || ((q.bssids[i][0]&1) && !gww_same_bytes(q.bssids[i],broadcast,6)))return GWW_ARGUMENT;
        for(unsigned j=0;j<i;j++)if(gww_same_bytes(q.bssids[i],q.bssids[j],6))return GWW_ARGUMENT;
    }
    if(!q.frequency_count){q.frequency_count=GWW_SCAN_CHANNELS;for(unsigned i=0;i<GWW_SCAN_CHANNELS;i++)q.frequencies[i]=gww_scan_frequencies[i];}
    for(unsigned i=0;i<q.frequency_count;i++) {
        if(!gww_channel(q.frequencies[i]))return GWW_ARGUMENT;
        for(unsigned j=0;j<i;j++)if(q.frequencies[i]==q.frequencies[j])return GWW_ARGUMENT;
    }
    unsigned channels=0;
    for(unsigned i=0;i<q.frequency_count;i++)
        if(!q.active || gwreg_channel(&s->regulatory,q.frequencies[i],&power,&gain))q.frequencies[channels++]=q.frequencies[i];
    if(!channels)return GWW_STATE;q.frequency_count=channels;
    /* Firmware constructs real probe requests. A wildcard BSSID must be all
     * ones; zero would put an invalid receiver/address on the wire. */
    if(q.active && !q.bssid_count){q.bssid_count=1;gwq_copy(q.bssids[0],broadcast,6);}
    if(q.active && !q.ssid_count){q.ssid_count=1;q.ssids[0].length=0;}
    unsigned flags=0x10000; /* STRICT_PASSIVE_ON_PCHN; never FORCE_ACTIVE_DFS. */
    if(!q.active)flags|=1;
    else {
        flags|=4|8|0x800; /* CCK/OFDM rates and DS IE for probe requests. */
        for(unsigned i=0;i<q.ssid_count;i++)if(!q.ssids[i].length)flags|=2;
    }
    uint8_t cmd[1024]={0};gwq_w32(cmd,0x3001);gww_tlv(cmd+4,77,156);uint8_t *p=cmd+4;
    uint32_t id=0xa000|((s->scan_id+1)&0xfff);gwq_w32(p+4,id);gwq_w32(p+8,0xa001);
    gwq_w32(p+16,q.connected?1:2);gwq_w32(p+20,0x7f);gwq_w32(p+24,q.connected?40:60);gwq_w32(p+28,110);
    gwq_w32(p+32,q.connected?100:50);gwq_w32(p+36,500);gwq_w32(p+48,50);gwq_w32(p+52,15000);
    gwq_w32(p+56,q.active?5:0);gwq_w32(p+60,flags);gwq_w32(p+64,q.connected?110:0);
    gwq_w32(p+68,q.frequency_count);gwq_w32(p+72,q.bssid_count);gwq_w32(p+76,q.ssid_count);gwq_w32(p+84,q.active?2:0);
    size_t off=164;gww_tlv(cmd+off,16,q.frequency_count*4);off+=4;
    for(unsigned i=0;i<q.frequency_count;i++,off+=4)gwq_w32(cmd+off,q.frequencies[i]);
    gww_tlv(cmd+off,19,q.ssid_count*36);off+=4;
    for(unsigned i=0;i<q.ssid_count;i++,off+=36){gwq_w32(cmd+off,q.ssids[i].length);gwq_copy(cmd+off+4,q.ssids[i].bytes,q.ssids[i].length);}
    gww_tlv(cmd+off,19,q.bssid_count*8);off+=4;
    for(unsigned i=0;i<q.bssid_count;i++,off+=8)gwq_copy(cmd+off,q.bssids[i],6);
    gww_tlv(cmd+off,17,0);off+=4;
    s->scan_request=q;s->scan_id=id;s->scan_reg_generation=s->regulatory.generation;s->scan_failure=0;s->scan_cancel_pending=0;
    s->scan_events=s->last_scan_event=s->last_scan_reason=s->scan_event_mismatches=0;
    s->scan_ev_log_count=0;
    s->mgmt_rx_log_count=0;
    s->mgmt_rx_events=s->mgmt_rx_beacons=s->mgmt_rx_drops=s->mgmt_rx_drop_reason=0;
    s->mgmt_rx_last_len=s->mgmt_rx_last_freq=s->mgmt_rx_last_chan=s->mgmt_rx_last_snr=s->mgmt_rx_last_status=s->mgmt_rx_last_fc=0;
    s->mgmt_rx_last_rssi=0;
    s->first_scan_ev_seen=0;
    s->first_scan_ev.event=s->first_scan_ev.reason=s->first_scan_ev.freq=0;
    s->first_scan_ev.req_id=s->first_scan_ev.scan_id=s->first_scan_ev.vdev_id=0;
    s->first_mgmt_rx_seen=0;s->first_mgmt_rx_len=s->first_mgmt_rx_status=s->first_mgmt_rx_freq=0;
    s->first_mgmt_rx_chan=s->first_mgmt_rx_snr=s->first_mgmt_rx_fc=s->first_mgmt_rx_bss=0;
    s->first_mgmt_rx_rssi=0;
    s->fail_event=s->fail_code=s->fail_len=s->fail_tag=s->fail_tlv_len=s->fail_reason=0;
    s->bss_count=0;for(unsigned i=0;i<GWW_BSS_MAX;i++)s->bss[i].ssid_len=0;
    s->scanning=1;s->scan_started=0;s->scan_deadline=io->now_ms(io->context)+20000;
    int e=gww_send(s,io,s->endpoint,cmd,off);if(e)gww_complete(s,io,(unsigned)e);return e;
}
static inline unsigned gww_scan_has_5g(const struct gww_scan_request *q) {
    if(!q)return 0u;
    if(!q->frequency_count)return 1u;
    for(unsigned i=0;i<q->frequency_count && i<GWW_SCAN_FREQ_MAX;i++)
        if(q->frequencies[i]>=3000u)return 1u;
    return 0u;
}
static inline int gww_scan(struct gww_state *s,const struct gww_io *io) {
    struct gww_scan_request q;for(size_t i=0;i<sizeof(q);i++)((uint8_t *)&q)[i]=0;
    return gww_scan_begin(s,io,&q);
}
static inline int gww_scan_cancel(struct gww_state *s,const struct gww_io *io) {
    if(!s || !io || !io->now_ms)return GWW_ARGUMENT;
    if(!s->scanning || s->scan_cancel_pending)return GWW_OK;
    uint8_t p[28]={0};gwq_w32(p,0x3002);gww_tlv(p+4,78,20);
    gwq_w32(p+8,0xa001);gwq_w32(p+12,s->scan_id);gwq_w32(p+24,s->pdev);
    s->scan_cancel_pending=1;if(!s->scan_failure)s->scan_failure=GWW_STATE;
    s->scan_deadline=io->now_ms(io->context)+5000;
    int e=gww_send(s,io,s->endpoint,p,sizeof(p));
    /* A failed STOP cannot release firmware ownership, including local
     * argument/endpoint failures that gww_send does not itself latch. */
    if(e){(void)gww_fail(s,(unsigned)e);gww_complete(s,io,(unsigned)e);}return e;
}
static inline void gww_tick(struct gww_state *s,const struct gww_io *io) {
    if(!s || !io || !io->now_ms)return;
    if(!s->scanning) {
        if(!s->error && s->fw_ready && s->hw_valid && s->regulatory.valid &&
           s->chan_list_generation!=s->regulatory.generation)(void)gww_send_scan_chan_list(s,io);
        return;
    }
    if(s->error){gww_complete(s,io,s->error);return;}
    if(!s->scan_cancel_pending && s->scan_reg_generation!=s->regulatory.generation) {
        unsigned power=0,gain=0;s->scan_reg_generation=s->regulatory.generation;
        if(s->scan_request.connected && !gwreg_channel(&s->regulatory,s->scan_request.home_frequency,&power,&gain)) {
            s->scan_failure=GWW_STATE;(void)gww_scan_cancel(s,io);return;
        }
        for(unsigned i=0;s->scan_request.active && i<s->scan_request.frequency_count;i++)
            if(!gwreg_channel(&s->regulatory,s->scan_request.frequencies[i],&power,&gain)) {
                s->scan_failure=GWW_STATE;(void)gww_scan_cancel(s,io);return;
            }
    }
    if(io->now_ms(io->context)<s->scan_deadline)return;
    if(!s->scan_cancel_pending){s->scan_failure=GWW_TIMEOUT;(void)gww_scan_cancel(s,io);return;}
    /* Firmware may still own the off-channel operation: prevent a new join
     * until transport recovery establishes quiescence. */
    (void)gww_fail(s,GWW_TIMEOUT);gww_complete(s,io,GWW_TIMEOUT);
}
#endif
