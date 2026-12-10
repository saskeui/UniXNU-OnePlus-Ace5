#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "fixtures/ath12k_wifi_station_layout.h"
#include "../ios16/wifi/giulia_wifi_wmi.h"
struct fixture {struct gww_state s;struct gww_io io;unsigned stage,sent,done,status,drop,fail,country_pending,country_invalid,country_timeout,encap_params,fail_param,ready_credits,ready_size,ready_max_ep,send_init_credits,multi_hw_modes,ext_country;uint64_t time;};
static size_t hardware_modes(uint8_t *b,unsigned modes) {
    memset(b,0,1024);gwq_w32(b,0x4009);gww_tlv(b+4,428,76);gww_tlv(b+84,530,8);gwq_w32(b+88,modes);
    size_t at=96;gww_tlv(b+at,18,modes*16);at+=4;
    for(unsigned i=0;i<modes;i++) {
        gww_tlv(b+at,529,12);gwq_w32(b+at+4,i);gwq_w32(b+at+8,i==0?1u:3u);at+=16;
    }
    gww_tlv(b+at,18,216);at+=4;gww_tlv(b+at,528,212);uint8_t *c=b+at+4;
    gwq_w32(c+4,1);gwq_w32(c+16,3);gwq_w32(c+48,3);gwq_w32(c+52,3);gwq_w32(c+80,3);gwq_w32(c+84,3);
    at+=216;gww_tlv(b+at,532,4);gwq_w32(b+at+4,2);return at+8;
}
static size_t hardware(uint8_t *b) {return hardware_modes(b,1);}
static int rx(struct fixture *f,unsigned ep,const void *p,size_t n){uint8_t b[2048]={0};b[0]=(uint8_t)ep;gwq_w16(b+2,(uint16_t)n);memcpy(b+8,p,n);return gww_receive(&f->s,&f->io,2,b,8+n);}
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
        gwq_w32(reply,1);gww_tlv(reply+4,32,76);gwq_w32(reply+8+36,2);gww_tlv(reply+84,16,128);
        const unsigned services[]={76,77,79,117};for(unsigned i=0;i<4;i++){unsigned bit=services[i];uint8_t *word=reply+88+4*(bit/4);gwq_w32(word,gwq_u32(word)|(1u<<(bit%4)));}
        int e=rx(f,1,reply,216);if(e)return e;
        return rx(f,1,reply,f->multi_hw_modes?hardware_modes(reply,f->multi_hw_modes):hardware(reply));}
    assert(ep==1&&pipe==3);
    if(f->send_init_credits) {
        uint8_t cr[16]={1,2,8,0,8,0,0,0,1,4,0,0,1,1,0,0};
        int ce=gww_receive(&f->s,&f->io,2,cr,sizeof(cr));if(ce)return ce;
    }
    if(msg==1){assert(bytes==340&&gwq_u16(cmd+6)==74&&gwq_u16(cmd+38)==75);assert(gwq_u32(cmd+36+32)==3);
        assert(gwq_u16(cmd+36)==sizeof(struct ath12k_wmi_resource_config_params)-4);
        assert(gwq_u32(cmd+36+offsetof(struct ath12k_wmi_resource_config_params,rx_decap_mode))==1);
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
    if(msg==WMI_STOP_SCAN_CMDID){assert(bytes==12+sizeof(struct wmi_stop_scan_cmd));return 0;}
    assert(msg==0x3001);assert(bytes==276&&gwq_u32(cmd+4+60)==0x10001&&gwq_u32(cmd+4+68)==22);
    assert(gwq_u16(cmd+166)==16&&gwq_u32(cmd+168)==2412&&gwq_u32(cmd+252)==5825);return 0;
}
static struct fixture *make(void){struct fixture *f=calloc(1,sizeof(*f));assert(f);f->io=(struct gww_io){f,sendmsg,pump,now,done};return f;}
static void scan_event(struct fixture *f,unsigned event,unsigned reason,uint32_t id){uint8_t b[36]={0};gwq_w32(b,0x3001);gww_tlv(b+4,36,28);gwq_w32(b+8,event);gwq_w32(b+12,reason);gwq_w32(b+20,0xa001);gwq_w32(b+24,id);assert(!rx(f,1,b,sizeof(b)));}
static void beacon(struct fixture *f,int corrupt){
    uint8_t b[136]={0};gwq_w32(b,0x7001);gww_tlv(b+4,44,68);gwq_w32(b+8+16,44);gwq_w32(b+8+44,(uint32_t)-54);gwq_w32(b+8+64,2412);
    gww_tlv(b+76,17,44);uint8_t *frame=b+80;frame[0]=0x80;frame[16]=2;frame[21]=7;gwq_w16(frame+32,100);gwq_w16(frame+34,0x11);
    frame[36]=0;frame[37]=corrupt?33:3;memcpy(frame+38,"AP1",3);frame[41]=1;frame[42]=1;frame[43]=0x82;
    assert(!rx(f,1,b,124));
}
int main(void){uint8_t mac[6]={2,1,2,3,4,5};struct fixture *f=make();assert(!gww_initialize(&f->s,&f->io,mac));assert(f->s.vdev&&f->s.fw_ready&&f->encap_params==2);
    assert(f->s.hw_valid&&f->s.service_ext&&!f->s.pdev&&!f->s.pmac&&f->s.fw_pdev==1);assert(gww_service(&f->s,117)&&gww_service(&f->s,79));
    assert(!gww_set_country_cn(&f->s,&f->io) && f->s.regulatory.valid && !f->country_pending && f->time>=3);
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
    /* WCN7850/kiwi live firmware profile: credit_size=2184 (>2048), MaxEndpoints=0,
     * credit_total=2, post-SETUP_COMPLETE_EX credit trailer (+2), 11 hw modes,
     * 5-array WMI_REG_CHAN_LIST_CC_EXT_EVENT, and 3-ARRAY_BYTE WMI_MGMT_RX_EVENT. */
    f=make();f->ready_credits=2;f->ready_size=2184;f->ready_max_ep=UINT32_MAX;
    f->send_init_credits=2;f->multi_hw_modes=11;f->ext_country=1;
    assert(!gww_initialize(&f->s,&f->io,mac));
    assert(f->s.credit_total==2 && f->s.credit_alloc==2 && f->s.credit_size==2184 && f->s.max_endpoints==0);
    assert(f->s.vdev && f->s.fw_ready && f->s.hw_valid);
    assert(!gww_set_country_cn(&f->s,&f->io) && f->s.regulatory.valid && f->s.regulatory.count==1);
    assert(!gww_scan(&f->s,&f->io));
    {
        uint8_t b[160]={0};gwq_w32(b,0x7001);gww_tlv(b+4,44,68);gwq_w32(b+8+16,44);gwq_w32(b+8+44,(uint32_t)-48);gwq_w32(b+8+64,2412);
        gww_tlv(b+76,17,44);uint8_t *frame=b+80;frame[0]=0x80;frame[16]=2;frame[21]=9;gwq_w16(frame+32,100);gwq_w16(frame+34,0x11);
        frame[36]=0;frame[37]=3;memcpy(frame+38,"W7A",3);frame[41]=1;frame[42]=1;frame[43]=0x82;
        gww_tlv(b+124,17,0);gww_tlv(b+128,17,0); /* trailing bpcc_bufp + ie_data ARRAY_BYTE TLVs */
        assert(!rx(f,1,b,132) && f->s.bss_count==1 && f->s.bss[0].ssid_len==3);
    }
    free(f);
    /* credit_total > 255 clamps RECV_ALLOC to 255 without failing HTC_MSG_READY_ID. */
    f=make();f->ready_credits=300;f->ready_size=4096;
    assert(!gww_initialize(&f->s,&f->io,mac) && f->s.credit_total==300 && f->s.credit_alloc==255);free(f);
    /* Zero credit_total or zero credit_size still fails with GWW_CREDITS. */
    f=make();{uint8_t zc[8]={1,0,0,0,0,8,8,0};assert(rx(f,0,zc,sizeof(zc))==GWW_CREDITS);}free(f);
    f=make();{uint8_t zs[8]={1,0,2,0,0,0,8,0};assert(rx(f,0,zs,sizeof(zs))==GWW_CREDITS);}free(f);
    puts("HTC/WMI model: initialization wire layouts, WCN7850 HTC credit/size/TLV compatibility, passive scan, received BSS parsing, completion, timeout and malformed packets passed");return 0;}
