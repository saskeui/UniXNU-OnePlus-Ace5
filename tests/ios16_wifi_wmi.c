#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "fixtures/ath12k_wifi_station_layout.h"
#include "../ios16/wifi/giulia_wifi_wmi.h"
struct fixture {struct gww_state s;struct gww_io io;unsigned stage,sent,done,status,drop,fail,country_pending,country_invalid,country_timeout,encap_params,fail_param,chan_list_sent,chan_list_active_chans,expect_5g_11a_only,event_trace_calls,last_trace_event,ready_credits,ready_size,ready_max_ep,ready_num_phy,send_init_credits,multi_hw_modes,ext_country,kiwi_profile,ext2_meta,svc365,svc179,send_mem_reqs,mem_alloc_calls,mem_clean_calls,dup_mem_req,overflow_mem_req;size_t last_trace_len;unsigned s7001_n,s7001_steps[32],s7001_chan,s7001_snr,s7001_len,s7001_st,s7001_freq,s7001_hex_len,evt_calls;int s7001_rssi;uint8_t s7001_hex[16];uint32_t fw_abi[6];uint64_t time,next_iova;uint8_t mem_pool[4096];size_t mem_used;};
static void mock_event_trace(void *v,unsigned ev,size_t len){struct fixture *f=v;f->event_trace_calls++;f->last_trace_event=ev;f->last_trace_len=len;}
static void mock_event_7001_trace(void *v,unsigned step,unsigned a,unsigned b,unsigned c,unsigned d,int e,unsigned freq,const uint8_t *hex,unsigned hex_len){
    struct fixture *f=v;(void)d;
    if(f->s7001_n<32u)f->s7001_steps[f->s7001_n++]=step;
    if(step==GWW_7001_STEP_HDR){f->s7001_chan=a;f->s7001_snr=b;f->s7001_len=c;f->s7001_st=d;f->s7001_rssi=e;f->s7001_freq=freq;}
    else if(step==GWW_7001_STEP_FRAME16){f->s7001_hex_len=hex_len;if(hex && hex_len<=16u)memcpy(f->s7001_hex,hex,hex_len);}
}
static void mock_station_event(void *v,unsigned ev,const uint8_t *p,size_t n){struct fixture *f=v;(void)p;(void)n;if(ev==0x7001)f->evt_calls++;}
static size_t build_5g_7001(uint8_t *ev,size_t cap,unsigned flen,unsigned tail_mode,const char *ssid,uint8_t bssid_last){
    assert(cap>=600u && flen>=180u && flen<=420u);
    memset(ev,0,cap);gwq_w32(ev,0x7001);gww_tlv(ev+4,44,68);
    gwq_w32(ev+8+0,44);gwq_w32(ev+8+4,33);gwq_w32(ev+8+16,flen);
    gwq_w32(ev+8+20,0);gwq_w32(ev+8+44,(uint32_t)-62);gwq_w32(ev+8+64,5220);
    gww_tlv(ev+76,17,flen);
    uint8_t *fr=ev+80;fr[0]=0x80;fr[16]=0x02;fr[20]=0x44;fr[21]=bssid_last;
    gwq_w16(fr+32,100);gwq_w16(fr+34,0x1111);
    size_t o=36,sl=strlen(ssid);
    fr[o++]=0;fr[o++]=(uint8_t)sl;memcpy(fr+o,ssid,sl);o+=sl;
    fr[o++]=1;fr[o++]=8;for(unsigned i=0;i<8;i++)fr[o++]=(uint8_t)(0x8c+i*2);
    fr[o++]=3;fr[o++]=1;fr[o++]=44;
    fr[o++]=45;fr[o++]=26;o+=26; /* HT Cap */
    fr[o++]=61;fr[o++]=22;o+=22; /* HT Op */
    fr[o++]=191;fr[o++]=12;o+=12; /* VHT Cap */
    fr[o++]=192;fr[o++]=5;o+=5; /* VHT Op */
    fr[o++]=255;fr[o++]=24;fr[o++]=35;o+=23; /* HE Cap */
    fr[o++]=255;fr[o++]=7;fr[o++]=36;o+=6; /* HE Op */
    assert(o+2<=flen && flen-o-2<=255);
    unsigned vlen=(unsigned)(flen-o-2);
    fr[o++]=221;fr[o++]=(uint8_t)vlen;fr[o++]=0x00;fr[o++]=0x50;fr[o++]=0xf2;fr[o++]=0x02;
    size_t total=80u+flen;
    if(tail_mode==1u){
        /* Match Wave 19 508B rx_desc: 4B WMI id + 496B payload (total 500B). */
        size_t need=500u-total;assert(need>=4u);
        gww_tlv(ev+total,17,(unsigned)(need-4u));total+=need;
    } else if(tail_mode==2u){
        /* Match Wave 19 520B rx_desc: 4B WMI id + 508B payload (total 512B) with bpcc_bufp(17) + ie_data(17). */
        gww_tlv(ev+total,17,4u);total+=8u; /* bpcc_bufp */
        gww_tlv(ev+total,17,12u);total+=16u; /* ie_data */
        if(total<512u){size_t need=512u-total;assert(need>=4u);gww_tlv(ev+total,44,(unsigned)(need-4u));total+=need;} /* dup tag 44 */
    } else if(tail_mode==3u){
        /* Duplicate tag 17 + trailing truncated TLV header (3B). */
        gww_tlv(ev+total,17,4u);total+=8u;
        ev[total++]=0x08;ev[total++]=0x00;ev[total++]=0x11;
    }
    assert(total<=cap);
    return total;
}
static int mock_alloc(void *v,size_t n,uint64_t *pa,void **va) {
    struct fixture *f=v;if(!n || n>sizeof(f->mem_pool)-f->mem_used)return 1;
    uint8_t *p=f->mem_pool+f->mem_used;memset(p,0xaa,n);
    *va=p;*pa=f->next_iova+f->mem_used;f->mem_used=(f->mem_used+n+15u)&~(size_t)15u;f->mem_alloc_calls++;return 0;
}
static void mock_clean(void *v,const void *p,size_t n) {
    struct fixture *f=v;const uint8_t *b=p;assert(n>0);
    for(size_t i=0;i<n;i++)assert(b[i]==0);
    f->mem_clean_calls++;
}
static size_t hardware_modes(uint8_t *b,unsigned modes,unsigned num_phy) {
    memset(b,0,1024);gwq_w32(b,0x4009);gww_tlv(b+4,428,76);gwq_w32(b+8+28,4u);gww_tlv(b+84,530,8);gwq_w32(b+88,modes);
    size_t at=96;gww_tlv(b+at,18,modes*16);at+=4;
    for(unsigned i=0;i<modes;i++) {
        gww_tlv(b+at,529,12);gwq_w32(b+at+4,i);gwq_w32(b+at+8,i==0?1u:3u);at+=16;
    }
    gww_tlv(b+at,18,216);at+=4;gww_tlv(b+at,528,212);uint8_t *c=b+at+4;
    gwq_w32(c+4,1);gwq_w32(c+16,3);gwq_w32(c+48,3);gwq_w32(c+52,3);gwq_w32(c+80,3);gwq_w32(c+84,3);
    at+=216;gww_tlv(b+at,532,4);gwq_w32(b+at+4,num_phy?num_phy:2u);return at+8;
}
static size_t hardware(uint8_t *b,unsigned num_phy) {return hardware_modes(b,1,num_phy);}
static int rx(struct fixture *f,unsigned ep,const void *p,size_t n){uint8_t b[GWW_MAX_FRAME]={0};b[0]=(uint8_t)ep;gwq_w16(b+2,(uint16_t)n);memcpy(b+8,p,n);return gww_receive(&f->s,&f->io,2,b,8+n);}
static uint64_t now(void *v){return ((struct fixture *)v)->time;}
static void done(void *v,unsigned status,uint32_t id){struct fixture *f=v;assert(id==f->s.scan_id);f->done++;f->status=status;}
static int country(struct fixture *f) {
    if(f->ext_country) {
        /* OnePlus SM8650 WMI_REG_CHAN_LIST_CC_EXT_EVENT carries 5 ARRAY_STRUCT TLVs. */
        uint8_t b[384]={0};gwq_w32(b,0x3a003);gww_tlv(b+4,938,312);
        b[16]='C';b[17]=f->country_invalid?'X':'N';gwq_w32(b+20,2);
        gwq_w32(b+40,20);gwq_w32(b+44,40);gwq_w32(b+56,1);
        size_t at=320;gww_tlv(b+at,18,20);at+=4;gww_tlv(b+at,937,16);
        gwq_w32(b+at+4,2402|(2482u<<16));gwq_w32(b+at+8,40|(20u<<16));at+=20;
        for(unsigned extra=0;extra<4;extra++){gww_tlv(b+at,18,0);at+=4;}
        return rx(f,1,b,at);
    }
    uint8_t b[84]={0};gwq_w32(b,0x3a001);gww_tlv(b+4,609,56);
    b[16]='C';b[17]=f->country_invalid?'X':'N';gwq_w32(b+20,2);
    gwq_w32(b+40,20);gwq_w32(b+44,40);gwq_w32(b+56,1);
    gww_tlv(b+64,18,16);gww_tlv(b+68,608,12);
    gwq_w32(b+72,2402|(2482u<<16));gwq_w32(b+76,40|(20u<<16));return rx(f,1,b,sizeof(b));
}
static int pump(void *v,unsigned us){struct fixture *f=v;f->time+=us/1000;
    if(f->country_pending && !f->country_timeout && !--f->country_pending)return country(f);
    if(!f->stage && !f->drop){uint8_t b[8]={0};gwq_w16(b,1);
        gwq_w16(b+2,(uint16_t)(f->ready_credits?f->ready_credits:16));
        gwq_w16(b+4,(uint16_t)(f->ready_size?f->ready_size:256));
        b[6]=(uint8_t)(f->ready_max_ep==UINT32_MAX?0:(f->ready_max_ep?f->ready_max_ep:8));
        f->stage=1;return rx(f,0,b,8);}return 0;}
static int sendmsg(void *v,unsigned pipe,const void *data,size_t bytes){struct fixture *f=v;const uint8_t *p=data;assert(bytes>=8&&gwq_u16(p+2)==bytes-8);f->sent++;
    if(f->fail)return 1;if(f->drop)return 0;const uint8_t *cmd=p+8;unsigned ep=p[0],msg=gwq_u32(cmd);
    uint8_t reply[1024]={0};
    if(!ep){assert(pipe==0);if((msg&0xffff)==2){
            unsigned expected_alloc=f->ready_credits?(f->ready_credits>255?255:f->ready_credits):16;
            assert(msg==0x1000002&&gwq_u32(cmd+4)==expected_alloc*256);gwq_w32(reply,0x1000003);reply[5]=1;gwq_w16(reply+6,2048);return rx(f,0,reply,12);}
        assert(msg==5);
        if(f->send_init_credits) {
            /* Zero-payload HTC_RECORD_CREDITS trailer sent right after SETUP_COMPLETE_EX
             * while host credits are already equal to credit_total. */
            uint8_t cr[16]={1,2,8,0,8,0,0,0,1,4,0,0,1,(uint8_t)f->send_init_credits,0,0};
            int ce=gww_receive(&f->s,&f->io,2,cr,sizeof(cr));if(ce)return ce;
        }
        gwq_w32(reply,1);gww_tlv(reply+4,32,76);
        for(unsigned i=0;i<6;i++)gwq_w32(reply+8+4+4*i,f->fw_abi[i]);
        gwq_w32(reply+8+36,2);
        unsigned nreqs=f->overflow_mem_req?(GWW_MEM_REQS_MAX+1):f->send_mem_reqs?4u:0u;
        gwq_w32(reply+8+72,nreqs);
        gww_tlv(reply+84,16,128);
        const unsigned services[]={76,77,79,117};for(unsigned i=0;i<4;i++){unsigned bit=services[i];uint8_t *word=reply+88+4*(bit/4);gwq_w32(word,gwq_u32(word)|(1u<<(bit%4)));}
        size_t sr_len=216;
        if(f->send_mem_reqs) {
            /* 4 wlan_host_mem_req entries: fixed units (2x17->2x20=40B),
             * per-vdev (bit0 -> 4x32=128B), per-peer (bit1 -> 17x16=272B),
             * and a 0-unit entry that must be skipped without error. */
            const uint32_t reqs[4][4]={{1,17,0,2},{2,32,1,0},{3,16,2,0},{4,64,0,0}};
            gww_tlv(reply+sr_len,18,4*20);sr_len+=4;
            for(unsigned i=0;i<4;i++,sr_len+=20) {
                gww_tlv(reply+sr_len,34,16);
                gwq_w32(reply+sr_len+4,f->dup_mem_req&&i==1?1u:reqs[i][0]);
                gwq_w32(reply+sr_len+8,reqs[i][1]);
                gwq_w32(reply+sr_len+12,reqs[i][2]);
                gwq_w32(reply+sr_len+16,reqs[i][3]);
            }
        }
        int e=rx(f,1,reply,sr_len);if(e)return e;
        if(f->kiwi_profile || f->ext2_meta || f->svc365 || f->svc179) {
            uint8_t avail[64]={0};gwq_w32(avail,3);gww_tlv(avail+4,559,20);gwq_w32(avail+8,128);
            /* Set bit 220 (EXT2_MSG = word 2 bit 28) and optionally bit 179 (EXTEND_ADDRESS = word 1 bit 19). */
            gwq_w32(avail+12+2*4,1u<<(220-192));
            if(f->svc179)gwq_w32(avail+12+1*4,1u<<(179-160));
            gww_tlv(avail+28,16,16);
            /* Bit 281 (REG_CC_EXT = word 0 bit 25), optionally bit 365 (PEER_METADATA_V1A_V1B = word 3 bit 13). */
            gwq_w32(avail+32+0*4,1u<<(281-256));
            if(f->svc365)gwq_w32(avail+32+3*4,1u<<(365-352));
            e=rx(f,1,avail,48);if(e)return e;
        }
        e=rx(f,1,reply,f->multi_hw_modes?hardware_modes(reply,f->multi_hw_modes,f->ready_num_phy):hardware(reply,f->ready_num_phy));if(e)return e;
        if(f->kiwi_profile || f->ext2_meta || f->svc365 || f->svc179) {
            uint8_t ext2[40]={0};gwq_w32(ext2,0x4022);gww_tlv(ext2+4,820,32);
            gwq_w32(ext2+8+28,f->ext2_meta);
            return rx(f,1,ext2,40);
        }
        return 0;}
    assert(ep==1&&pipe==3);
    if(f->send_init_credits) {
        uint8_t cr[16]={1,2,8,0,8,0,0,0,1,4,0,0,1,1,0,0};
        int ce=gww_receive(&f->s,&f->io,2,cr,sizeof(cr));if(ce)return ce;
    }
    if(msg==1){unsigned expected_chunks=f->send_mem_reqs?3u:0u;
        assert(p[5]==0u); /* Per-endpoint HTC seq: WMI_INIT_CMDID is seq 0 on ep=1. */
        assert(bytes==384+expected_chunks*20 && gwq_u16(cmd+6)==74 && gwq_u16(cmd+38)==75);
        for(unsigned i=0;i<6;i++)assert(gwq_u32(cmd+8+4*i)==f->fw_abi[i]);
        assert(gwq_u32(cmd+32)==expected_chunks);
        assert(gwq_u16(cmd+36)==GWW_RESOURCE_CONFIG_BYTES-4u);
        assert(gwq_u32(cmd+36+24)==64u && gwq_u32(cmd+36+252)==4u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,bmiss_offload_max_vdev))==4u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,gtk_offload_max_vdev))==3u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,num_msdu_desc))==1056u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,beacon_tx_offload_max_vdev))==4u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,num_wow_filters))==0u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,num_keep_alive_pattern))==6u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,max_tdls_concurrent_sleep_sta))==1u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,max_tdls_concurrent_buffer_sta))==1u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,num_ocb_vdevs))==1u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,num_ocb_channels))==2u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,num_ocb_schedules))==2u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,bpf_instruction_size))==2048u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,max_num_dbs_scan_duty_cycle))==7u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,twt_ap_pdev_count))==(f->ready_num_phy?f->ready_num_phy:2u));
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,twt_ap_sta_count))==32u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,max_bssid_indicator))==4u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,max_rnr_neighbours))==16u);
        assert(gwq_u32(cmd+36+292)==8u && gwq_u32(cmd+36+296)==2u);
        assert(gwq_u32(cmd+36+328)==2u && gwq_u32(cmd+36+332)==2u);
        assert(gwq_u32(cmd+36+32)==3);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,rx_decap_mode))==1);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,flag1))==((1u<<30)|32u));
        unsigned expected_meta=f->svc365?2u:(f->ext2_meta&3u);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,flags2))==(512u|(expected_meta<<4)));
        assert(gwq_u32(cmd+36+324)==4u);
        assert(gwq_u16(cmd+372)==expected_chunks*20u && gwq_u16(cmd+374)==18u);
        if(f->send_mem_reqs) {
            const uint32_t expected_ids[3]={1,2,3},expected_sizes[3]={40,128,272};
            for(unsigned i=0;i<3;i++) {
                const uint8_t *q=cmd+376+i*20;
                assert(gwq_u16(q)==16 && gwq_u16(q+2)==76);
                assert(gwq_u32(q+4)==expected_ids[i] && gwq_u32(q+12)==expected_sizes[i]);
                assert(gwq_u32(q+8)!=0);
                assert(gwq_u32(q+16)==(f->svc179?(uint32_t)(f->next_iova>>32):0u));
            }
        }
        gwq_w32(reply,2);gww_tlv(reply+4,35,52);reply[8+24]=2;return rx(f,1,reply,60);}
    if(msg==0x5001){assert(bytes==96&&gwq_u32(cmd+12)==2&&gwq_u32(cmd+32)==0);assert(gwq_u32(cmd+60)==0&&gwq_u32(cmd+76)==1);return 0;}
    if(msg==WMI_VDEV_SET_PARAM_CMDID) {
        assert(bytes==12+sizeof(struct wmi_vdev_set_param_cmd));
        assert(gwq_u16(cmd+4)==sizeof(struct wmi_vdev_set_param_cmd)-4 && gwq_u16(cmd+6)==WMI_TAG_VDEV_SET_PARAM_CMD);
        assert(!gwq_u32(cmd+4+offsetof(struct wmi_vdev_set_param_cmd,vdev_id)));
        unsigned parameter=gwq_u32(cmd+4+offsetof(struct wmi_vdev_set_param_cmd,param_id));
        assert(parameter==(f->encap_params?WMI_VDEV_PARAM_RX_DECAP_TYPE:WMI_VDEV_PARAM_TX_ENCAP_TYPE));
        assert(gwq_u32(cmd+4+offsetof(struct wmi_vdev_set_param_cmd,param_value))==2);
        if(f->fail_param==parameter)return 1;
        f->encap_params++;return 0;
    }
    if(msg==0x3a004){assert(bytes==28&&gwq_u16(cmd+6)==647&&gwq_u32(cmd+8)==0&&cmd[16]=='C'&&cmd[17]=='N');f->country_pending=3;return 0;}
    if(msg==0x3003) {
        /* WMI_SCAN_CHAN_LIST_CMDID: fixed param (tag 79, len 12) + ARRAY_STRUCT (tag 18) of 22 wmi_channel (tag 80, len 24). */
        assert(bytes==8+4+16+4+GWW_SCAN_CHANNELS*28u);
        assert(gwq_u16(cmd+4)==12u && gwq_u16(cmd+6)==79u);
        assert(gwq_u32(cmd+8)==GWW_SCAN_CHANNELS && gwq_u32(cmd+12)==0u && gwq_u32(cmd+16)==0u);
        assert(gwq_u16(cmd+20)==GWW_SCAN_CHANNELS*28u && gwq_u16(cmd+22)==18u);
        unsigned active=0;
        for(unsigned i=0;i<GWW_SCAN_CHANNELS;i++) {
            const uint8_t *ch=cmd+24+i*28u;
            assert(gwq_u16(ch)==24u && gwq_u16(ch+2)==80u);
            unsigned freq=gwq_u32(ch+4);
            assert(freq==gww_scan_frequencies[i] && gwq_u32(ch+8)==freq && gwq_u32(ch+12)==0u);
            unsigned info=gwq_u32(ch+16);
            unsigned expected_ht_he=(freq<3000u || !f->expect_5g_11a_only)?((1u<<11)|(1u<<17)):0u;
            unsigned expected_vht=(freq>=3000u && !f->expect_5g_11a_only)?(1u<<12):0u;
            assert((info&0x3fu)==(freq<3000u?1u:0u));
            assert((info&((1u<<11)|(1u<<12)|(1u<<17)))==(expected_ht_he|expected_vht));
            if(!(info&(1u<<7))){active++;assert(((gwq_u32(ch+20)>>16)&0xffu)==20u && ((gwq_u32(ch+24)>>8)&0xffu)==20u);}
            else assert(gwq_u32(ch+20)==0u && gwq_u32(ch+24)==0u);
        }
        f->chan_list_sent++;f->chan_list_active_chans=active;return 0;
    }
    if(msg==WMI_STOP_SCAN_CMDID){assert(bytes==12+sizeof(struct wmi_stop_scan_cmd));return 0;}
    assert(msg==0x3001);assert(bytes==276&&gwq_u32(cmd+4+60)==0x10001&&gwq_u32(cmd+4+68)==22);
    assert(gwq_u16(cmd+166)==16&&gwq_u32(cmd+168)==2412&&gwq_u32(cmd+252)==5825);return 0;
}
static struct fixture *make(void){struct fixture *f=calloc(1,sizeof(*f));assert(f);f->io=(struct gww_io){f,sendmsg,pump,now,done};f->next_iova=0x22800000ull;f->s.mem_context=f;f->s.mem_alloc=mock_alloc;f->s.mem_clean=mock_clean;return f;}
static void scan_event(struct fixture *f,unsigned event,unsigned reason,uint32_t id){uint8_t b[36]={0};gwq_w32(b,0x3001);gww_tlv(b+4,36,28);gwq_w32(b+8,event);gwq_w32(b+12,reason);gwq_w32(b+20,0xa001);gwq_w32(b+24,id);assert(!rx(f,1,b,sizeof(b)));}
static void beacon(struct fixture *f,int corrupt){
    uint8_t b[136]={0};gwq_w32(b,0x7001);gww_tlv(b+4,44,68);gwq_w32(b+8+16,44);gwq_w32(b+8+44,(uint32_t)-54);gwq_w32(b+8+64,2412);
    gww_tlv(b+76,17,44);uint8_t *frame=b+80;frame[0]=0x80;frame[16]=2;frame[21]=7;gwq_w16(frame+32,100);gwq_w16(frame+34,0x11);
    frame[36]=0;frame[37]=corrupt?33:3;memcpy(frame+38,"AP1",3);frame[41]=1;frame[42]=1;frame[43]=0x82;
    assert(!rx(f,1,b,124));
}
int main(void){uint8_t mac[6]={2,1,2,3,4,5};struct fixture *f=make();assert(!gww_initialize(&f->s,&f->io,mac));assert(f->s.vdev&&f->s.fw_ready&&f->encap_params==2);
    assert(f->s.hw_valid&&f->s.service_ext&&!f->s.pdev&&!f->s.pmac&&f->s.fw_pdev==1&&f->s.num_phy==2&&f->s.max_bssid_indicator==4);assert(gww_service(&f->s,117)&&gww_service(&f->s,79));
    assert(!gww_set_country_cn(&f->s,&f->io) && f->s.regulatory.valid && !f->country_pending && f->time>=3);
    assert(f->chan_list_sent==1 && f->chan_list_active_chans==13 && f->s.chan_list_count==GWW_SCAN_CHANNELS && f->s.chan_list_active==13);
    unsigned sent=f->sent;assert(!gww_set_country_cn(&f->s,&f->io) && f->sent==sent);
    assert(!gww_scan(&f->s,&f->io));assert(gww_scan(&f->s,&f->io)==GWW_BUSY);beacon(f,1);assert(!f->s.bss_count);beacon(f,0);
    assert(f->s.bss_count==1&&f->s.bss[0].ssid_len==3&&f->s.bss[0].rssi==-54&&f->s.bss[0].capability==0x11);
    scan_event(f,2,0,f->s.scan_id+1);assert(f->s.scanning&&!f->done);scan_event(f,1,0,f->s.scan_id);assert(f->s.scan_started);
    scan_event(f,2,0,f->s.scan_id);assert(!f->s.scanning&&f->done==1&&!f->status);beacon(f,0);assert(f->s.bss_count==1);
    assert(!gww_scan(&f->s,&f->io));assert(!f->s.bss_count);f->time+=20000;gww_tick(&f->s,&f->io);
    assert(f->s.scanning && f->s.scan_cancel_pending && f->done==1);scan_event(f,2,1,f->s.scan_id);
    assert(f->done==2&&f->status==GWW_TIMEOUT);free(f);
    f=make();f->drop=1;assert(gww_initialize(&f->s,&f->io,mac)==GWW_TIMEOUT&&!f->s.vdev);free(f);
    f=make();f->fail=1;assert(gww_initialize(&f->s,&f->io,mac)==GWW_TRANSPORT&&!f->s.vdev);free(f);
    f=make();assert(!gww_initialize(&f->s,&f->io,mac));uint8_t bad[16]={1,2,8,0,8,0,0,0,1,4,0,0,1,255,0,0};
    assert(gww_receive(&f->s,&f->io,2,bad,sizeof(bad))==GWW_CREDITS);free(f);
    f=make();uint8_t packet[12]={0,0,100,0};assert(gww_receive(&f->s,&f->io,2,packet,12)==GWW_FRAME);free(f);
    f=make();assert(!gww_initialize(&f->s,&f->io,mac));f->country_invalid=1;
    assert(gww_set_country_cn(&f->s,&f->io)==GWW_FIRMWARE && !f->s.regulatory.valid);free(f);
    f=make();assert(!gww_initialize(&f->s,&f->io,mac));f->country_timeout=1;uint64_t start=f->time;
    assert(gww_set_country_cn(&f->s,&f->io)==GWW_TIMEOUT && !f->s.regulatory.valid && f->time-start==5000);free(f);
    f=make();f->fail_param=WMI_VDEV_PARAM_RX_DECAP_TYPE;
    assert(gww_initialize(&f->s,&f->io,mac)==GWW_TRANSPORT && !f->s.vdev && f->encap_params==1);free(f);
    /* WCN7850/kiwi live firmware profile: credit_size=2176 (>2048), MaxEndpoints=0,
     * credit_total=2, post-SETUP_COMPLETE_EX credit trailer (+2), 11 hw modes,
     * fw_abi echo, WMI_SERVICE_READY_EVENT mem_reqs allocation (4 reqs -> 3 chunks),
     * service 179/220/281/365, EXT2 target_cap_flags, IPA_DISABLE in flag1,
     * 5-array WMI_REG_CHAN_LIST_CC_EXT_EVENT, and 3-ARRAY_BYTE WMI_MGMT_RX_EVENT. */
    f=make();f->ready_credits=2;f->ready_size=2176;f->ready_max_ep=UINT32_MAX;f->ready_num_phy=3;
    f->send_init_credits=2;f->multi_hw_modes=11;f->ext_country=1;
    f->kiwi_profile=1;f->ext2_meta=1;f->svc365=1;f->svc179=1;f->send_mem_reqs=1;
    f->next_iova=UINT64_C(0x120000000);
    f->fw_abi[0]=0x01000000u;f->fw_abi[1]=1822u;f->fw_abi[2]=0x5f414351u;f->fw_abi[3]=0x4c4du;
    assert(!gww_initialize(&f->s,&f->io,mac));
    assert(f->s.credit_total==2 && f->s.credit_alloc==2 && f->s.credit_size==2176 && f->s.max_endpoints==0);
    assert(f->s.vdev && f->s.fw_ready && f->s.hw_valid && f->s.service_ext2 && f->s.num_phy==3);
    assert(f->s.mem_req_count==4 && f->s.mem_alloc_count==3 && f->s.mem_total_bytes==440);
    assert(f->mem_alloc_calls==3 && f->mem_clean_calls==3);
    assert(f->s.init_flag1==0x40000020u && f->s.init_flags2==0x220u);
    assert(!gww_set_country_cn(&f->s,&f->io) && f->s.regulatory.valid && f->s.regulatory.count==1);
    assert(!gww_scan(&f->s,&f->io));
    {
        uint8_t b[160]={0};gwq_w32(b,0x7001);gww_tlv(b+4,44,68);gwq_w32(b+8+16,44);gwq_w32(b+8+44,(uint32_t)-48);gwq_w32(b+8+64,2412);
        gww_tlv(b+76,17,44);uint8_t *frame=b+80;frame[0]=0x80;frame[16]=2;frame[21]=9;gwq_w16(frame+32,100);gwq_w16(frame+34,0x11);
        frame[36]=0;frame[37]=3;memcpy(frame+38,"W7A",3);frame[41]=1;frame[42]=1;frame[43]=0x82;
        gww_tlv(b+124,17,0);gww_tlv(b+128,17,0); /* trailing bpcc_bufp + ie_data ARRAY_BYTE TLVs */
        assert(!rx(f,1,b,132) && f->s.bss_count==1 && f->s.bss[0].ssid_len==3);
        /* Kiwi CE2 supports >2048 B WMI events (up to 3520 B) without GWW_ARGUMENT. */
        uint8_t big_evt[2600]={0};gwq_w32(big_evt,0x16005);
        assert(!rx(f,1,big_evt,sizeof(big_evt)) && f->s.last_event==0x16005);
    }
    free(f);
    /* Without service 365, EXT2 target_cap_flags bits 1:0 drive RX_PEER_METADATA_VERSION. */
    f=make();f->ext2_meta=1;
    assert(!gww_initialize(&f->s,&f->io,mac) && f->s.init_flags2==0x210u);free(f);
    /* Missing allocator when firmware requests host memory fails cleanly. */
    f=make();f->send_mem_reqs=1;f->s.mem_alloc=NULL;
    assert(gww_initialize(&f->s,&f->io,mac)==GWW_TRANSPORT && !f->s.fw_ready);free(f);
    /* Duplicate req_id or overflowing num_mem_reqs fails closed with GWW_FIRMWARE. */
    f=make();f->send_mem_reqs=1;f->dup_mem_req=1;
    assert(gww_initialize(&f->s,&f->io,mac)==GWW_FIRMWARE && !f->s.service_ready);free(f);
    f=make();f->overflow_mem_req=1;
    assert(gww_initialize(&f->s,&f->io,mac)==GWW_FIRMWARE && !f->s.service_ready);free(f);
    /* credit_total > 255 clamps RECV_ALLOC to 255 without failing HTC_MSG_READY_ID. */
    f=make();f->ready_credits=300;f->ready_size=4096;
    assert(!gww_initialize(&f->s,&f->io,mac) && f->s.credit_total==300 && f->s.credit_alloc==255);free(f);
    /* Zero credit_total or zero credit_size still fails with GWW_CREDITS. */
    f=make();{uint8_t zc[8]={1,0,0,0,0,8,8,0};assert(rx(f,0,zc,sizeof(zc))==GWW_CREDITS);}free(f);
    f=make();{uint8_t zs[8]={1,0,2,0,0,0,8,0};assert(rx(f,0,zs,sizeof(zs))==GWW_CREDITS);}free(f);
    /* Real Ace 5 WCN7850 kiwi_v2 amss20.bin (0x019ab9e0) encodes 0x3a003 with
     * min_bw=0, max_bw=40/160, n2=1, n5=3 (arr=80), inner element tag 608
     * (0x260) and len 16 (0x10), followed by priority (tag 1062) and FCC
     * arrays. Accept min_bw=0 and both tag 608 and spec tag 937 on 0x3a003,
     * reject max_bw=0 / min_bw>max_bw / bad tags/lengths, and enforce PSD bit 0. */
    {
        struct gwreg_state reg;memset(&reg,0,sizeof(reg));
        uint8_t ev[440]={0};size_t at=0;
        gww_tlv(ev+at,938,312);at+=4;
        ev[4+8]='C';ev[4+9]='N';gwq_w32(ev+4+12,2);
        gwq_w32(ev+4+32,0);gwq_w32(ev+4+36,40);gwq_w32(ev+4+40,0);gwq_w32(ev+4+44,160);
        gwq_w32(ev+4+48,1);gwq_w32(ev+4+52,3); /* exact live Ace 5 CN: n2=1, n5=3, arr=80 */
        at=316;
        gww_tlv(ev+at,18,4*20);at+=4;
        gww_tlv(ev+at,608,16);gwq_w32(ev+at+4,2402|(2482u<<16));gwq_w32(ev+at+8,40|(20u<<16)|(6u<<24));at+=20;
        gww_tlv(ev+at,608,16);gwq_w32(ev+at+4,5170|(5250u<<16));gwq_w32(ev+at+8,80|(23u<<16)|(6u<<24));at+=20;
        gww_tlv(ev+at,608,16);gwq_w32(ev+at+4,5250|(5330u<<16));gwq_w32(ev+at+8,80|(20u<<16)|(6u<<24));gwq_w32(ev+at+12,8);at+=20;
        gww_tlv(ev+at,608,16);gwq_w32(ev+at+4,5735|(5835u<<16));gwq_w32(ev+at+8,80|(30u<<16)|(6u<<24));at+=20;
        gww_tlv(ev+at,18,8);at+=4;gww_tlv(ev+at,1062,4);at+=8;
        gww_tlv(ev+at,18,0);at+=4;
        assert(gwreg_receive(&reg,0x3a003,ev,at) && reg.valid && !reg.error && reg.count==4);
        assert(reg.last_reason==GWREG_REASON_NONE && reg.last_array==80 && reg.last_tag0==608 && reg.last_len0==16);
        assert(reg.min_bw[0]==0 && reg.max_bw[0]==40 && reg.min_bw[1]==0 && reg.max_bw[1]==160);
        unsigned pwr=0,gain=0;
        assert(gwreg_channel(&reg,2412,&pwr,&gain) && pwr==40 && gain==12);
        assert(gwreg_channel(&reg,5180,&pwr,&gain) && pwr==46 && gain==12);
        assert(gwreg_channel(&reg,5745,&pwr,&gain) && pwr==60 && gain==12);
        /* Zero max_bw or min_bw > max_bw still fails closed with GWREG_REASON_BW. */
        gwq_w32(ev+4+36,0);
        assert(!gwreg_receive(&reg,0x3a003,ev,at) && !reg.valid && reg.last_reason==GWREG_REASON_BW);
        gwq_w32(ev+4+36,40);gwq_w32(ev+4+32,80);
        assert(!gwreg_receive(&reg,0x3a003,ev,at) && !reg.valid && reg.last_reason==GWREG_REASON_BW);
        gwq_w32(ev+4+32,0);
        /* PSD bit 0 in psd_power_info disables legacy TX even on 2.4 GHz. */
        gwq_w32(ev+320+16,1);
        assert(gwreg_receive(&reg,0x3a003,ev,at) && reg.valid && !gwreg_channel(&reg,2412,&pwr,&gain));
        gwq_w32(ev+320+16,0);
        /* Wrong inner tag (609) or wrong inner length fails closed with diagnostics. */
        gww_tlv(ev+320,609,16);
        assert(!gwreg_receive(&reg,0x3a003,ev,at) && !reg.valid && reg.error && reg.last_reason==GWREG_REASON_RULE_HDR && reg.last_tag0==609);
        gww_tlv(ev+320,608,12);
        assert(!gwreg_receive(&reg,0x3a003,ev,at) && !reg.valid && reg.last_reason==GWREG_REASON_RULE_HDR && reg.last_len0==12);
        /* Legacy 0x3a001 still rejects tag 937. */
        uint8_t leg[80]={0};gww_tlv(leg,609,56);leg[4+8]='C';leg[4+9]='N';gwq_w32(leg+4+12,2);
        gwq_w32(leg+4+32,0);gwq_w32(leg+4+36,40);gwq_w32(leg+4+48,1);
        gww_tlv(leg+60,18,16);gww_tlv(leg+64,937,12);gwq_w32(leg+68,2402|(2482u<<16));gwq_w32(leg+72,40|(20u<<16));
        assert(!gwreg_receive(&reg,0x3a001,leg,sizeof(leg)) && !reg.valid && reg.last_reason==GWREG_REASON_RULE_HDR);
    }
    /* WMI_MGMT_RX_EVENTID (0x7001) ath12k fallback: derive 2.4/5 GHz frequency
     * from channel when chan_freq==0, derive rssi from snr-95 when rssi>=0,
     * and track scan/mgmt diagnostic counters accurately. */
    {
        f=make();assert(!gww_initialize(&f->s,&f->io,mac));assert(!gww_set_country_cn(&f->s,&f->io));
        assert(!gww_scan(&f->s,&f->io));
        /* Mismatched scan event increments scan_event_mismatches and records trace entry without ending scan. */
        scan_event(f,1,0,f->s.scan_id+5);
        assert(f->s.scan_events==1 && f->s.scan_event_mismatches==1 && f->s.scanning);
        assert(f->s.scan_ev_log_count==1 && f->s.scan_ev_log[0].event==1 && f->s.scan_ev_log[0].scan_id==f->s.scan_id+5);
        /* Dynamic regulatory update refreshes WMI_SCAN_CHAN_LIST_CMDID via gww_tick once scan ends. */
        scan_event(f,1,0,f->s.scan_id);scan_event(f,2,0,f->s.scan_id);assert(!f->s.scanning);
        assert(f->s.scan_ev_log_count==3 && f->s.scan_ev_log[2].event==2 && f->s.scan_ev_log[2].reason==0);
        assert(f->s.first_scan_ev_seen==1 && f->s.first_scan_ev.event==1 && f->s.first_scan_ev.scan_id==f->s.scan_id+5);
        unsigned prev_cl=f->chan_list_sent;f->s.regulatory.generation++;
        gww_tick(&f->s,&f->io);assert(f->chan_list_sent==prev_cl+1 && f->s.chan_list_generation==f->s.regulatory.generation);
        assert(!gww_scan(&f->s,&f->io));assert(f->s.scan_ev_log_count==0);
        /* 2.4 GHz channel=6 (2437 MHz), chan_freq=0, rssi=0, snr=37 -> rssi=-58. */
        uint8_t b[160]={0};gwq_w32(b,0x7001);gww_tlv(b+4,44,68);
        gwq_w32(b+8+0,6);gwq_w32(b+8+4,37);gwq_w32(b+8+16,44);gwq_w32(b+8+44,0);gwq_w32(b+8+64,0);
        gww_tlv(b+76,17,44);uint8_t *fr=b+80;fr[0]=0x80;fr[16]=2;fr[21]=0x31;gwq_w16(fr+32,100);gwq_w16(fr+34,0x11);
        fr[36]=0;fr[37]=3;memcpy(fr+38,"2G6",3);fr[41]=1;fr[42]=1;fr[43]=0x82;
        assert(!rx(f,1,b,124));
        assert(f->s.bss_count==1 && f->s.bss[0].frequency==2437 && f->s.bss[0].rssi==-58);
        assert(f->s.mgmt_rx_events==1 && f->s.mgmt_rx_beacons==1 && !f->s.mgmt_rx_drops);
        /* 5 GHz channel=149 (5745 MHz), chan_freq=0, rssi=0, snr=41 -> rssi=-54. */
        gwq_w32(b+8+0,149);gwq_w32(b+8+4,41);fr[21]=0x32;memcpy(fr+38,"5G9",3);
        assert(!rx(f,1,b,124));
        assert(f->s.bss_count==2 && f->s.bss[1].frequency==5745 && f->s.bss[1].rssi==-54);
        /* Non-zero status beacon records drop reason 7 without adding BSS. */
        gwq_w32(b+8+20,1);fr[21]=0x33;
        assert(!rx(f,1,b,124) && f->s.bss_count==2 && f->s.mgmt_rx_drops==1 && f->s.mgmt_rx_drop_reason==7);
        /* Verify first_mgmt_rx snapshot is populated. */
        assert(f->s.first_mgmt_rx_seen==1 && f->s.first_mgmt_rx_freq==2437 && f->s.first_mgmt_rx_chan==6 && f->s.first_mgmt_rx_rssi==-58 && f->s.first_mgmt_rx_bss==1);
        assert(f->s.mgmt_rx_log_count==3 && f->s.mgmt_rx_log[0].freq==2437 && f->s.mgmt_rx_log[1].freq==5745 && f->s.mgmt_rx_log[2].status==1);
        /* Trailing malformed bytes after valid tag 44 + tag 17 on 0x7001 must NOT latch fatal GWW_FRAME. */
        gwq_w32(b+8+20,0);gwq_w32(b+8+0,6);fr[21]=0x34;memcpy(fr+38,"2G7",3);
        b[124]=0xaa;b[125]=0xbb; /* 2-byte non-TLV trailing padding */
        assert(!rx(f,1,b,126) && !f->s.error && f->s.bss_count==3);
        assert(f->s.mgmt_rx_log_count==4 && f->s.mgmt_rx_log[3].bss==3);
        /* Duplicate tag 44 on 0x7001 keeps the first occurrence and stays non-fatal;
         * scan_ev_log and mgmt_rx_log both cap at 12 entries. */
        gww_tlv(b+124,44,4);
        assert(!rx(f,1,b,132) && !f->s.error && f->s.mgmt_rx_log_count==5);
        for(unsigned i=0;i<10;i++)assert(!rx(f,1,b,132) && !f->s.error);
        assert(f->s.mgmt_rx_log_count==GWW_MGMT_RX_LOG_MAX && GWW_MGMT_RX_LOG_MAX==12u);
        for(unsigned i=0;i<15;i++)scan_event(f,8,7,f->s.scan_id);
        assert(f->s.scan_ev_log_count==GWW_SCAN_EV_LOG_MAX && GWW_SCAN_EV_LOG_MAX==12u);
        /* Short/missing tag 44 on 0x7001 drops non-fatally (reason 8) and records diagnostics. */
        uint8_t bad44[24]={0};gwq_w32(bad44,0x7001);gww_tlv(bad44+4,44,16);
        assert(!rx(f,1,bad44,24) && !f->s.error && f->s.mgmt_rx_drops==2 && f->s.mgmt_rx_drop_reason==8 && f->s.fail_event==0x7001 && f->s.fail_tag==44 && f->s.fail_tlv_len==16);
        /* Missing/short tag 17 on 0x7001 drops non-fatally (reason 9) without latching GWW_FRAME. */
        uint8_t bad17[84]={0};gwq_w32(bad17,0x7001);gww_tlv(bad17+4,44,68);gwq_w32(bad17+8+16,50);gww_tlv(bad17+76,17,4);
        assert(!rx(f,1,bad17,84) && !f->s.error && f->s.mgmt_rx_drops==3 && f->s.mgmt_rx_drop_reason==9);
        /* Reset mgmt_rx_log_count when a new scan begins (replenish 2 HTC credits for 276B cmd). */
        scan_event(f,1,0,f->s.scan_id);scan_event(f,2,0,f->s.scan_id);assert(!f->s.scanning);
        {uint8_t cr[16]={1,2,8,0,8,0,0,0,1,4,0,0,1,2,0,0};assert(!gww_receive(&f->s,&f->io,2,cr,sizeof(cr)));}
        assert(!gww_scan(&f->s,&f->io) && f->s.mgmt_rx_log_count==0);
        /* Valid critical events still latch GWW_FRAME with diagnostic metadata. */
        uint8_t bad_scan[16]={0};gwq_w32(bad_scan,0x3001);gww_tlv(bad_scan+4,36,8);
        assert(rx(f,1,bad_scan,16)==GWW_FRAME && f->s.error==GWW_FRAME && f->s.fail_event==0x3001 && f->s.fail_tag==36 && f->s.fail_tlv_len==8);
        free(f);
    }
    /* Synthetic 5 GHz (freq=5220, chan=44) Wi-Fi 6/7 beacons with rich IE chains
     * (HT/VHT/HE/EHT/RSN/RNR/MBSSID/vendor) at exact live lengths 388, 387, 391. */
    {
        const unsigned lens[3]={388u,387u,391u};
        const char *ssids[3]={"WIFI7_A","WIFI7_B","WIFI7_C"};
        f=make();assert(!gww_initialize(&f->s,&f->io,mac));assert(!gww_set_country_cn(&f->s,&f->io));
        assert(!gww_scan(&f->s,&f->io));
        for(unsigned k=0;k<3;k++) {
            unsigned flen=lens[k];
            uint8_t ev[512]={0};gwq_w32(ev,0x7001);gww_tlv(ev+4,44,68);
            gwq_w32(ev+8+0,44);gwq_w32(ev+8+4,32+k);gwq_w32(ev+8+16,flen);
            gwq_w32(ev+8+20,0);gwq_w32(ev+8+44,(uint32_t)(-64+(int)k));gwq_w32(ev+8+64,5220);
            gww_tlv(ev+76,17,flen);
            uint8_t *fr=ev+80;fr[0]=0x80;fr[16]=0x02;fr[20]=0x44;fr[21]=(uint8_t)(0x10+k);
            gwq_w16(fr+32,100);gwq_w16(fr+34,0x1111);
            size_t o=36;
            fr[o++]=0;fr[o++]=7;memcpy(fr+o,ssids[k],7);o+=7;
            fr[o++]=1;fr[o++]=8;for(unsigned i=0;i<8;i++)fr[o++]=(uint8_t)(0x8c+i*2);
            fr[o++]=3;fr[o++]=1;fr[o++]=44;
            fr[o++]=7;fr[o++]=6;memcpy(fr+o,"CN \x24\x04\x1e",6);o+=6;
            fr[o++]=48;fr[o++]=20;o+=20; /* RSN */
            fr[o++]=45;fr[o++]=26;o+=26; /* HT Cap */
            fr[o++]=61;fr[o++]=22;o+=22; /* HT Op */
            fr[o++]=127;fr[o++]=10;o+=10; /* Extended Cap */
            fr[o++]=191;fr[o++]=12;o+=12; /* VHT Cap */
            fr[o++]=192;fr[o++]=5;o+=5; /* VHT Op */
            fr[o++]=201;fr[o++]=16;o+=16; /* RNR */
            fr[o++]=71;fr[o++]=24;o+=24; /* MBSSID */
            fr[o++]=255;fr[o++]=24;fr[o++]=35;o+=23; /* HE Cap */
            fr[o++]=255;fr[o++]=7;fr[o++]=36;o+=6; /* HE Op */
            fr[o++]=255;fr[o++]=20;fr[o++]=108;o+=19; /* EHT Cap */
            fr[o++]=255;fr[o++]=10;fr[o++]=106;o+=9; /* EHT Op */
            /* Pad with Vendor IE (221) to exact target frame length. */
            assert(o+2<=flen && flen-o-2<=255);
            unsigned vlen=(unsigned)(flen-o-2);
            fr[o++]=221;fr[o++]=(uint8_t)vlen;fr[o++]=0x00;fr[o++]=0x50;fr[o++]=0xf2;fr[o++]=0x02;
            o=flen;
            size_t total=80u+flen;
            if(k==1){ev[total]=0xde;ev[total+1]=0xad;total+=2;} /* trailing non-TLV bytes */
            assert(!rx(f,1,ev,total)&&!f->s.error);
            assert(f->s.bss_count==k+1&&f->s.bss[k].frequency==5220&&f->s.bss[k].ie_bytes==flen-36);
            assert(f->s.bss[k].ssid_len==7&&!memcmp(f->s.bss[k].ssid,ssids[k],7));
        }
        assert(f->s.mgmt_rx_events==3&&f->s.mgmt_rx_beacons==3&&!f->s.mgmt_rx_drops);
        free(f);
    }
    /* Wave 19A: gww_set_scan_chan_list_mode toggles 5 GHz MODE_11A-only safely,
     * event_trace fires before parsing (even on malformed events), and
     * gww_scan_has_5g detects default/5 GHz scan requests accurately. */
    {
        struct gww_scan_request sq={0};
        assert(gww_scan_has_5g(NULL)==0u && gww_scan_has_5g(&sq)==1u);
        sq.frequency_count=3;sq.frequencies[0]=2412;sq.frequencies[1]=2437;sq.frequencies[2]=2462;
        assert(gww_scan_has_5g(&sq)==0u);
        sq.frequency_count=1;sq.frequencies[0]=5180;
        assert(gww_scan_has_5g(&sq)==1u);
        sq.frequency_count=2;sq.frequencies[0]=2412;sq.frequencies[1]=5745;
        assert(gww_scan_has_5g(&sq)==1u);
        f=make();f->ready_credits=32;f->s.event_trace_context=f;f->s.event_trace=mock_event_trace;
        assert(!gww_initialize(&f->s,&f->io,mac));assert(!gww_set_country_cn(&f->s,&f->io));
        assert(f->event_trace_calls>0 && !f->s.chan_list_5g_11a_only);
        assert(gww_set_scan_chan_list_mode(&f->s,&f->io,2u)==GWW_ARGUMENT);
        f->expect_5g_11a_only=1;
        unsigned prev_cl=f->chan_list_sent;
        assert(!gww_set_scan_chan_list_mode(&f->s,&f->io,1u));
        assert(f->chan_list_sent==prev_cl+1 && f->s.chan_list_5g_11a_only==1u);
        /* Fail closed on transport error, refund HTC credits, and restore prior mode flag. */
        unsigned prev_credits=f->s.credits;
        f->fail=1;
        assert(gww_set_scan_chan_list_mode(&f->s,&f->io,0u)==GWW_TRANSPORT && f->s.chan_list_5g_11a_only==1u);
        assert(f->s.credits==prev_credits);
        f->fail=0;f->s.error=0;
        f->expect_5g_11a_only=0;
        assert(!gww_set_scan_chan_list_mode(&f->s,&f->io,0u));
        assert(f->chan_list_sent==prev_cl+2 && !f->s.chan_list_5g_11a_only);
        assert(!gww_scan(&f->s,&f->io));
        assert(gww_set_scan_chan_list_mode(&f->s,&f->io,1u)==GWW_BUSY && !f->s.chan_list_5g_11a_only);
        /* event_trace fires BEFORE TLV parsing fails on malformed 0x3001. */
        unsigned prev_ev=f->event_trace_calls;
        uint8_t bad_ev[16]={0};gwq_w32(bad_ev,0x3001);gww_tlv(bad_ev+4,36,8);
        assert(rx(f,1,bad_ev,16)==GWW_FRAME);
        assert(f->event_trace_calls==prev_ev+1 && f->last_trace_event==0x3001 && f->last_trace_len==12u);
        free(f);
    }
    /* Wave 20A: 508 B (n=496) and 520 B (n=508) 5 GHz 0x7001 beacons with HT/VHT/HE IEs,
     * duplicate tag 17 (bpcc_bufp/ie_data), duplicate tag 44, truncated trailing TLV,
     * breadcrumb sequence verification, and hdr_only / cap500 A/B isolation modes. */
    {
        uint8_t ev[600];
        size_t t508=build_5g_7001(ev,sizeof(ev),388u,1u,"W20_496",0x51);
        assert(t508==500u); /* 8B HTC + 4B WMI id + 496B payload = 508B rx_desc */
        f=make();f->s.event_7001_trace_context=f;f->s.event_7001_trace=mock_event_7001_trace;
        f->s.event_context=f;f->s.event=mock_station_event;
        assert(!gww_initialize(&f->s,&f->io,mac));assert(!gww_set_country_cn(&f->s,&f->io));
        assert(!gww_scan(&f->s,&f->io));
        assert(!rx(f,1,ev,t508) && !f->s.error && f->s.bss_count==1 && f->evt_calls==1);
        const unsigned expect_norm[9]={GWW_7001_STEP_TLV44_OK,GWW_7001_STEP_TLV17_OK,GWW_7001_STEP_HDR,
            GWW_7001_STEP_FRAME16,GWW_7001_STEP_BCN_IN,GWW_7001_STEP_BCN_OUT,GWW_7001_STEP_LOG_OUT,
            GWW_7001_STEP_EVT_IN,GWW_7001_STEP_EVT_OUT};
        assert(f->s7001_n==9u && !memcmp(f->s7001_steps,expect_norm,sizeof(expect_norm)));
        assert(f->s7001_chan==44u && f->s7001_snr==33u && f->s7001_len==388u && f->s7001_st==0u && f->s7001_rssi==-62 && f->s7001_freq==5220u);
        assert(f->s7001_hex_len==16u && f->s7001_hex[0]==0x80u);
        /* 520 B rx_desc (n=508) with bpcc_bufp + ie_data + duplicate tag 44. */
        size_t t520=build_5g_7001(ev,sizeof(ev),388u,2u,"W20_508",0x52);
        assert(t520==512u); /* 8B HTC + 4B WMI id + 508B payload = 520B rx_desc */
        f->s7001_n=0;
        assert(!rx(f,1,ev,t520) && !f->s.error && f->s.bss_count==2 && f->evt_calls==2);
        assert(f->s7001_n==9u && !memcmp(f->s7001_steps,expect_norm,sizeof(expect_norm)));
        /* Truncated trailing TLV after duplicate tag 17 stays non-fatal. */
        size_t ttrunc=build_5g_7001(ev,sizeof(ev),388u,3u,"W20_TRN",0x53);
        f->s7001_n=0;
        assert(!rx(f,1,ev,ttrunc) && !f->s.error && f->s.bss_count==3 && f->evt_calls==3);
        assert(f->s7001_n==9u && !memcmp(f->s7001_steps,expect_norm,sizeof(expect_norm)));
        /* hdr_only mode logs header+hex and returns 0 BEFORE gww_beacon/event. */
        f->s.rx_7001_mode=GWW_7001_HDR_ONLY;f->s7001_n=0;
        unsigned prev_bcn=f->s.mgmt_rx_beacons,prev_bss=f->s.bss_count,prev_evt=f->evt_calls;
        t520=build_5g_7001(ev,sizeof(ev),388u,2u,"W20_HDR",0x54);
        assert(!rx(f,1,ev,t520) && !f->s.error);
        assert(f->s.mgmt_rx_beacons==prev_bcn && f->s.bss_count==prev_bss && f->evt_calls==prev_evt);
        const unsigned expect_hdr[5]={GWW_7001_STEP_TLV44_OK,GWW_7001_STEP_TLV17_OK,GWW_7001_STEP_HDR,GWW_7001_STEP_FRAME16,GWW_7001_STEP_SKIP_HDR};
        assert(f->s7001_n==5u && !memcmp(f->s7001_steps,expect_hdr,sizeof(expect_hdr)));
        /* cap500 mode processes n=496 and drops n=508 BEFORE gww_beacon/event. */
        f->s.rx_7001_mode=GWW_7001_CAP500;f->s7001_n=0;
        t508=build_5g_7001(ev,sizeof(ev),388u,1u,"W20_C496",0x55);
        assert(!rx(f,1,ev,t508) && !f->s.error && f->s.bss_count==prev_bss+1 && f->evt_calls==prev_evt+1);
        assert(f->s7001_n==9u && !memcmp(f->s7001_steps,expect_norm,sizeof(expect_norm)));
        f->s7001_n=0;
        t520=build_5g_7001(ev,sizeof(ev),388u,2u,"W20_C508",0x56);
        assert(!rx(f,1,ev,t520) && !f->s.error && f->s.bss_count==prev_bss+1 && f->evt_calls==prev_evt+1);
        const unsigned expect_cap[5]={GWW_7001_STEP_TLV44_OK,GWW_7001_STEP_TLV17_OK,GWW_7001_STEP_HDR,GWW_7001_STEP_FRAME16,GWW_7001_STEP_SKIP_CAP};
        assert(f->s7001_n==5u && !memcmp(f->s7001_steps,expect_cap,sizeof(expect_cap)));
        free(f);
    }
    /* Wave 21A: Large 1024 B+ 5 GHz / Wi-Fi 7 beacons (up to 1500+ B within CE buffer)
     * validate the entire IE chain, store a complete IE prefix <= GWW_IE_MAX without
     * splitting any IE mid-TLV, and drop frames whose RSN/WPA IE lies past 1024 B. */
    {
        f=make();assert(!gww_initialize(&f->s,&f->io,mac));assert(!gww_set_country_cn(&f->s,&f->io));
        assert(!gww_scan(&f->s,&f->io));
        /* Case 1: exact 1060 B frame (1024 B of IEs) stored completely. */
        uint8_t ev[2048];
        memset(ev,0,sizeof(ev));
        unsigned flen=36u+GWW_IE_MAX; /* 1060 B */
        gwq_w32(ev,0x7001);gww_tlv(ev+4,44,68);
        gwq_w32(ev+8+0,44);gwq_w32(ev+8+4,38);gwq_w32(ev+8+16,flen);
        gwq_w32(ev+8+20,0);gwq_w32(ev+8+44,(uint32_t)-57);gwq_w32(ev+8+64,5220);
        gww_tlv(ev+76,17,flen);
        uint8_t *fr=ev+80;fr[0]=0x80;fr[16]=0x02;fr[20]=0x55;fr[21]=0x01;
        gwq_w16(fr+32,100);gwq_w16(fr+34,0x1111);
        size_t o=36;
        fr[o++]=0;fr[o++]=7;memcpy(fr+o,"W21_EXA",7);o+=7;
        fr[o++]=1;fr[o++]=8;for(unsigned i=0;i<8;i++)fr[o++]=(uint8_t)(0x8c+i*2);
        fr[o++]=3;fr[o++]=1;fr[o++]=44;
        fr[o++]=48;fr[o++]=20;o+=20; /* RSN within first 1024 B */
        while(flen-o>257u){fr[o++]=221;fr[o++]=255;o+=255;}
        assert(flen-o>=2u && flen-o<=257u);
        {unsigned vlen=(unsigned)(flen-o-2u);fr[o++]=221;fr[o++]=(uint8_t)vlen;}o=flen;
        assert(!rx(f,1,ev,80u+flen) && !f->s.error && f->s.bss_count==1);
        assert(f->s.bss[0].ie_bytes==GWW_IE_MAX && f->s.bss[0].frequency==5220 && f->s.bss[0].rssi==-57);
        assert(f->s.bss[0].ssid_len==7 && !memcmp(f->s.bss[0].ssid,"W21_EXA",7));
        /* Case 2: 1500 B Wi-Fi 7 beacon (1464 B of IEs, RSN early, vendor/EHT tail past 1024 B). */
        memset(ev,0,sizeof(ev));
        flen=1500u;
        gwq_w32(ev,0x7001);gww_tlv(ev+4,44,68);
        gwq_w32(ev+8+0,149);gwq_w32(ev+8+4,35);gwq_w32(ev+8+16,flen);
        gwq_w32(ev+8+20,0);gwq_w32(ev+8+44,(uint32_t)-60);gwq_w32(ev+8+64,5745);
        gww_tlv(ev+76,17,flen);
        fr=ev+80;fr[0]=0x50;fr[16]=0x02;fr[20]=0x55;fr[21]=0x02;
        gwq_w16(fr+32,100);gwq_w16(fr+34,0x1111);
        o=36;
        fr[o++]=0;fr[o++]=7;memcpy(fr+o,"W21_BIG",7);o+=7;
        fr[o++]=1;fr[o++]=8;for(unsigned i=0;i<8;i++)fr[o++]=(uint8_t)(0x8c+i*2);
        fr[o++]=3;fr[o++]=1;fr[o++]=149;
        fr[o++]=48;fr[o++]=20;o+=20; /* RSN within first 1024 B */
        fr[o++]=255;fr[o++]=24;fr[o++]=35;o+=23; /* HE Cap */
        fr[o++]=255;fr[o++]=20;fr[o++]=108;o+=19; /* EHT Cap */
        while(o-36u+257u<=GWW_IE_MAX){fr[o++]=221;fr[o++]=255;o+=255;}
        /* Add a vendor IE that intentionally straddles the 1024 B boundary. */
        size_t remain_cap=GWW_IE_MAX-(o-36u);
        assert(remain_cap>20u);
        fr[o++]=221;fr[o++]=200;o+=200; /* crosses GWW_IE_MAX cleanly */
        while(flen-o>257u){fr[o++]=221;fr[o++]=255;o+=255;}
        {unsigned vlen=(unsigned)(flen-o-2u);fr[o++]=221;fr[o++]=(uint8_t)vlen;}o=flen;
        assert(!rx(f,1,ev,80u+flen) && !f->s.error && f->s.bss_count==2);
        assert(f->s.bss[1].ie_bytes<=GWW_IE_MAX && f->s.bss[1].ie_bytes==GWW_IE_MAX-remain_cap);
        assert(f->s.bss[1].frequency==5745 && f->s.bss[1].rssi==-60);
        assert(f->s.bss[1].ssid_len==7 && !memcmp(f->s.bss[1].ssid,"W21_BIG",7));
        /* Verify stored IE prefix ends on an exact IE boundary. */
        for(size_t at=0;at<f->s.bss[1].ie_bytes;){
            assert(f->s.bss[1].ie_bytes-at>=2u);
            unsigned ilen=f->s.bss[1].ie[at+1];
            assert(ilen<=f->s.bss[1].ie_bytes-at-2u);
            at+=2u+ilen;
        }
        /* Case 3: 1200 B beacon with RSN IE hidden past 1024 B drops safely (drop_reason=1). */
        memset(ev,0,sizeof(ev));
        flen=1200u;
        gwq_w32(ev,0x7001);gww_tlv(ev+4,44,68);
        gwq_w32(ev+8+0,149);gwq_w32(ev+8+4,30);gwq_w32(ev+8+16,flen);
        gwq_w32(ev+8+20,0);gwq_w32(ev+8+44,(uint32_t)-65);gwq_w32(ev+8+64,5745);
        gww_tlv(ev+76,17,flen);
        fr=ev+80;fr[0]=0x80;fr[16]=0x02;fr[20]=0x55;fr[21]=0x03;
        gwq_w16(fr+32,100);gwq_w16(fr+34,0x1111);
        o=36;
        fr[o++]=0;fr[o++]=7;memcpy(fr+o,"W21_SEC",7);o+=7;
        fr[o++]=1;fr[o++]=8;for(unsigned i=0;i<8;i++)fr[o++]=(uint8_t)(0x8c+i*2);
        while(o-36u<=GWW_IE_MAX){fr[o++]=221;fr[o++]=255;o+=255;}
        fr[o++]=48;fr[o++]=20;o+=20; /* RSN past 1024 B */
        {unsigned vlen=(unsigned)(flen-o-2u);fr[o++]=221;fr[o++]=(uint8_t)vlen;}o=flen;
        assert(!rx(f,1,ev,80u+flen) && !f->s.error && f->s.bss_count==2);
        assert(f->s.mgmt_rx_drops==1u && f->s.mgmt_rx_drop_reason==1u);
        /* Case 4: 1200 B beacon with corrupt IE past 1024 B drops safely (drop_reason=4). */
        memset(ev,0,sizeof(ev));
        flen=1200u;
        gwq_w32(ev,0x7001);gww_tlv(ev+4,44,68);
        gwq_w32(ev+8+0,149);gwq_w32(ev+8+4,30);gwq_w32(ev+8+16,flen);
        gwq_w32(ev+8+20,0);gwq_w32(ev+8+44,(uint32_t)-65);gwq_w32(ev+8+64,5745);
        gww_tlv(ev+76,17,flen);
        fr=ev+80;fr[0]=0x80;fr[16]=0x02;fr[20]=0x55;fr[21]=0x04;
        gwq_w16(fr+32,100);gwq_w16(fr+34,0x1111);
        o=36;
        fr[o++]=0;fr[o++]=7;memcpy(fr+o,"W21_BAD",7);o+=7;
        fr[o++]=1;fr[o++]=8;for(unsigned i=0;i<8;i++)fr[o++]=(uint8_t)(0x8c+i*2);
        while(o-36u<=GWW_IE_MAX){fr[o++]=221;fr[o++]=255;o+=255;}
        fr[o++]=221;fr[o++]=255; /* overflows frame length */
        assert(!rx(f,1,ev,80u+flen) && !f->s.error && f->s.bss_count==2);
        assert(f->s.mgmt_rx_drops==2u && f->s.mgmt_rx_drop_reason==4u);
        free(f);
    }
    puts("HTC/WMI model: initialization wire layouts, WCN7850 HTC credit/size/TLV compatibility, passive scan, 5GHz Wi-Fi 6/7 len=388/387/391, 508/520B & 1060/1500B beacons, 11a-only chan_list toggle, pre-parse event_trace, 0x7001 breadcrumbs & hdr_only/cap500 modes, received BSS parsing, completion, timeout and malformed packets passed");return 0;}
