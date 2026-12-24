/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 WCN7850 station transport and iOS16 IO80211 compatibility service.
 * Ownership starts after a checked enumerated or prepared UEFI handoff.
 * The worker serializes all device access. User clients queue requests and
 * read snapshots; they cannot name MMIO/DMA addresses or upload firmware.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <libkern/c++/OSData.h>
#include <mach-o/loader.h>
#include <arm/machine_routines.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/thread_act.h>
#include <pexpert/pexpert.h>
extern "C" {
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kern_event.h>
#include <sys/sockio.h>
#include <sys/kpi_mbuf.h>
#include <net/if.h>
#include <net/if_var.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/if_types.h>
#include <net/kpi_interface.h>
#include <net/if_ether.h>
#include <sys/random.h>
extern unsigned long gPhysBase,gPhysSize,gVirtBase;
}
#include "giulia_wifi_pci.h"
#include "giulia_wifi_link.h"
#include "giulia_wifi_smmu.h"
#include "giulia_wifi_mhi.h"
#include "giulia_wifi_ce.h"
#include "giulia_wifi_apple.h"
#include "giulia_wifi_firmware.h"
#include "giulia_wifi_firmware_pin.h"
#include "../platform/giulia_platform_qmp.h"
#include "giulia_wifi_pmu.h"
#include "giulia_wifi_mapping.h"
#include "giulia_wifi_network.h"
#include "giulia_wifi_dp.h"
#include "giulia_wifi_station.h"
#include "giulia_wifi_rsn.h"
#include "giulia_wifi_rsn_crypto.h"
#include "giulia_wifi_security.h"
#include "giulia_wifi_pmf_crypto.h"

#ifndef GIULIA_PLATFORM_BROKER_ENABLED
#define GIULIA_PLATFORM_BROKER_ENABLED 1
#endif
#if GIULIA_PLATFORM_BROKER_ENABLED
#include "../platform/giulia_platform_resources.h"
#endif

#define GW_ARENA_BYTES GWMAP_ARENA_BYTES
#define GW_IOVA GWMAP_IOVA
#define GW_CE_OFFSET GWMAP_CE_OFFSET
#define GW_ALLOC_START GWMAP_ALLOC_START
class IO80211Controller;
class IO80211Interface;
struct giulia_wifi_runtime {
    IO80211Controller *owner;IOLock *lock;
    vm_offset_t root,config,parf,smmu,bar;
    vm_offset_t link_maps[GWL_REGIONS];
    IOMemoryDescriptor *mmio_memory[GWMAP_REGIONS];
    IOMemoryMap *mmio_maps[GWMAP_REGIONS];
    struct gwmap_dma dma;unsigned mapping_error;
    struct gwl_state link_state;unsigned handoff_mode;uint64_t link_started;
    IOBufferMemoryDescriptor *arena,*tables;
    IOMemoryDescriptor *firmware_memory;IOMemoryMap *firmware_map;
    uint8_t *memory;uint64_t arena_pa,table_pa;
    struct gwp_state pci;struct gwp_sid_state sid;struct gwp_msi_state msi;
    struct gws_state translation;struct gwm_state mhi;struct gwq_state qmi;
    struct gwc_state ce;struct gww_state wmi;struct gwf_view firmware;
    struct gwd_state dp;struct gwd_io dio;size_t dp_offset;
    struct gwt_state station;struct gwr_state rsn;
    struct gns_state security;
    struct gwn_join join,profile;struct gwt_request join_request;
    struct gww_scan_request scan_request;
    unsigned profile_valid,profile_connected,retry_count,scan_kind,scan_wait,reclaim_pending,join_automatic;
    unsigned scan_notice_pending,scan_notice_status;uint32_t scan_notice_id;
    uint32_t join_scan_id;uint64_t retry_at,next_roam_scan,join_deadline;
    struct gwn_queue tx_queue,rx_queue,eapol_queue;
    unsigned network_available,join_pending,disconnect_pending,rsn_started,link_pending,assoc_notice;
    unsigned net_result,net_status,mgmt_cookie,net_token,net_tx_errors,net_rx_drops;
    struct gwp_io pio;struct gws_io sio;struct gwm_io mio;struct gwq_io qio;struct gwc_io cio;struct gww_io wio;
    ifnet_t interface;uint8_t mac[6];unsigned ready,powered,scan_pending,stage,error,quarantine,qmp_retained;
    IO80211Interface *service;unsigned stopping,worker_running;
    const char *error_domain,*operation;unsigned pci_trace,smmu_last_offset,smmu_last_value,smmu_seen,debug_wait;
    unsigned mhi_last_offset,mhi_last_value,mhi_seen;
    unsigned post_en0_stage,ioctl_log_count,scan_log_count,idle_clean,scan_dump_pending;
    uint32_t scan_ev_first_logged,mgmt_rx_first_logged,mgmt_rx_drop_logged;
    uint32_t bar_window_cached;unsigned bar_window_valid;
    volatile unsigned scan_step;volatile uint32_t last_bar_off;
    unsigned scan_poll_iter,scan_hb_lines;uint64_t scan_hb_next_ms;
    uint32_t scan_ev_logged_id,scan_ev_logged_count,mgmt_rx_logged_id,mgmt_rx_logged_count;
    uint32_t post_rx_trace_id;
    unsigned post_rx_trace_active,post_rx_step_trace_active,post_rx_trace_is_5g,post_rx_trace_lines,post_rx_trace_iters;
    unsigned wmi_7001_trace_lines;
    unsigned assoc_trace_lines,assoc_trace_7001;
    unsigned scan_chan_list_req;
    struct gwn_packet rx_deliver_scratch;
    struct gns_packet sec_packet_scratch;
    uint8_t sec_frame_scratch[GWT_MGMT_MAX];
};
/* Wi-Fi's APSS QMP session. Platform-enabled profiles also hold the common
 * mailbox lease from open through close; another AOP client cannot enter a
 * still-pending session even though the IPCC route membership is shared. */
static struct {
    vm_offset_t ram,ipcc;
    const void *lease;
#if GIULIA_PLATFORM_BROKER_ENABLED
    const void *platform_lease;
    struct gpr_token platform_token;
#endif
    giulia_wifi_runtime *owner;
    struct qpt_state state;
} gw_qmp;
static unsigned gw_terminal_go,gw_terminal_waiting,gw_terminal_busy;
static giulia_wifi_runtime *gw_active_runtime;
static unsigned gw_uc_open_count(void);
static unsigned gw_uc_req_count(void);
static giulia_wifi_runtime *gw_terminal_acquire(void) {
    __atomic_fetch_add(&gw_terminal_busy,1u,__ATOMIC_ACQ_REL);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    giulia_wifi_runtime *r=__atomic_load_n(&gw_active_runtime,__ATOMIC_ACQUIRE);
    if(!r || !r->lock){__atomic_fetch_sub(&gw_terminal_busy,1u,__ATOMIC_ACQ_REL);return NULL;}
    return r;
}
static void gw_terminal_release(void) {
    __atomic_fetch_sub(&gw_terminal_busy,1u,__ATOMIC_ACQ_REL);
}
static void gw_terminal_detach(giulia_wifi_runtime *r) {
    giulia_wifi_runtime *expected=r;
    (void)__atomic_compare_exchange_n(&gw_active_runtime,&expected,(giulia_wifi_runtime *)NULL,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    while(__atomic_load_n(&gw_terminal_busy,__ATOMIC_ACQUIRE))IOSleep(1);
}
static bool gw_lock_try(IOLock *lock,unsigned timeout_ms) {
    if(!lock)return false;
    for(unsigned i=0;i<=timeout_ms;i++) {
        if(IOLockTryLock(lock))return true;
        if(i<timeout_ms)IOSleep(1);
    }
    return false;
}
static __attribute__((noinline)) int gw_terminal_queue_scan_band(giulia_wifi_runtime *r,unsigned active,unsigned band) {
    if(!r || !r->lock || active>1 || band>11u)return 1;
    int result=1;
    if(!gw_lock_try(r->lock,200u))return 3;
    if(r->ready && r->powered && r->network_available && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)) {
        if(r->join_pending || r->disconnect_pending || r->scan_pending || r->wmi.scanning ||
           (r->station.phase!=GWT_IDLE && r->station.phase!=GWT_RUN))result=2;
        else {
            gwn_clear(&r->scan_request,sizeof(r->scan_request));
            r->scan_request.active=active;
            r->wmi.rx_7001_mode=GWW_7001_NORMAL;
            if(band==1u) {
                r->scan_request.frequency_count=3u;
                r->scan_request.frequencies[0]=2412u;
                r->scan_request.frequencies[1]=2437u;
                r->scan_request.frequencies[2]=2462u;
                r->scan_chan_list_req=1u;
            } else if(band==2u) {
                r->scan_request.frequency_count=13u;
                for(unsigned i=0;i<13u;i++)r->scan_request.frequencies[i]=(uint16_t)(2412u+i*5u);
                r->scan_chan_list_req=1u;
            } else if(band==3u || band==6u || band==8u || band==9u) {
                r->scan_request.frequency_count=4u;
                for(unsigned i=0;i<4u;i++)r->scan_request.frequencies[i]=(uint16_t)(5180u+i*20u);
                r->scan_chan_list_req=(band==6u)?2u:1u;
                if(band==8u)r->wmi.rx_7001_mode=GWW_7001_HDR_ONLY;
                else if(band==9u)r->wmi.rx_7001_mode=GWW_7001_CAP500;
            } else if(band==4u || band==7u) {
                r->scan_request.frequency_count=5u;
                for(unsigned i=0;i<5u;i++)r->scan_request.frequencies[i]=(uint16_t)(5745u+i*20u);
                r->scan_chan_list_req=(band==7u)?2u:1u;
            } else if(band==5u) {
                r->scan_request.frequency_count=1u;
                r->scan_request.frequencies[0]=5180u;
                r->scan_chan_list_req=1u;
            } else if(band==10u) {
                static const uint16_t freqs_5g[9]={5180u,5200u,5220u,5240u,5745u,5765u,5785u,5805u,5825u};
                r->scan_request.frequency_count=9u;
                for(unsigned i=0;i<9u;i++)r->scan_request.frequencies[i]=freqs_5g[i];
                r->scan_chan_list_req=1u;
            } else if(band==11u) {
                r->scan_request.frequency_count=(unsigned)GWW_SCAN_CHANNELS;
                for(unsigned i=0;i<GWW_SCAN_CHANNELS;i++)r->scan_request.frequencies[i]=gww_scan_frequencies[i];
                r->scan_chan_list_req=1u;
            } else {
                r->scan_chan_list_req=1u;
            }
            r->scan_pending=1;result=0;
        }
    }
    IOLockUnlock(r->lock);
    return result;
}
static __attribute__((noinline)) int gw_terminal_queue_chan_list_full(giulia_wifi_runtime *r) {
    if(!r || !r->lock)return 1;
    int result=1;
    if(!gw_lock_try(r->lock,200u))return 3;
    if(r->ready && r->powered && r->network_available && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)) {
        if(r->join_pending || r->disconnect_pending || r->scan_pending || r->wmi.scanning ||
           (r->station.phase!=GWT_IDLE && r->station.phase!=GWT_RUN))result=2;
        else {r->scan_chan_list_req=1u;result=0;}
    }
    IOLockUnlock(r->lock);
    return result;
}
static __attribute__((noinline)) int gw_terminal_queue_scan(giulia_wifi_runtime *r,unsigned active) {
    return gw_terminal_queue_scan_band(r,active,0u);
}
static __attribute__((noinline)) void gw_log_bss_snapshot(giulia_wifi_runtime *r,const char *source) {
    if(!r || !r->lock)return;
    enum { max_show=32u };
    struct {
        uint8_t bssid[6];char ssid[33];uint8_t ssid_len;
        uint16_t frequency,beacon,capability;int16_t rssi,noise;
    } snap[max_show];
    struct gww_scan_ev_log ev_log[GWW_SCAN_EV_LOG_MAX];
    unsigned ev_log_count=0;
    unsigned count=0,copied=0,scan_status=0,scan_ev=0,last_ev=0,last_rsn=0,ev_mis=0;
    unsigned mgmt_ev=0,mgmt_bcn=0,mgmt_drop=0,mgmt_dr=0,last_len=0,last_freq=0,last_ch=0,last_snr=0,last_st=0,last_fc=0;
    int last_rssi=0;uint32_t scan_id=0;
    if(!gw_lock_try(r->lock,200u)) {
        IOLog("GIULIA WIFI BSS: source=%s lock-busy timeout_ms=200\n",source?source:"unknown");
        return;
    }
    count=r->wmi.bss_count;if(count>GWW_BSS_MAX)count=GWW_BSS_MAX;
    copied=count>max_show?max_show:count;
    scan_id=r->wmi.scan_id;scan_status=r->wmi.scan_status;
    scan_ev=r->wmi.scan_events;last_ev=r->wmi.last_scan_event;last_rsn=r->wmi.last_scan_reason;ev_mis=r->wmi.scan_event_mismatches;
    ev_log_count=r->wmi.scan_ev_log_count>GWW_SCAN_EV_LOG_MAX?GWW_SCAN_EV_LOG_MAX:r->wmi.scan_ev_log_count;
    for(unsigned i=0;i<ev_log_count;i++)ev_log[i]=r->wmi.scan_ev_log[i];
    mgmt_ev=r->wmi.mgmt_rx_events;mgmt_bcn=r->wmi.mgmt_rx_beacons;mgmt_drop=r->wmi.mgmt_rx_drops;mgmt_dr=r->wmi.mgmt_rx_drop_reason;
    last_len=r->wmi.mgmt_rx_last_len;last_freq=r->wmi.mgmt_rx_last_freq;last_ch=r->wmi.mgmt_rx_last_chan;
    last_snr=r->wmi.mgmt_rx_last_snr;last_rssi=r->wmi.mgmt_rx_last_rssi;last_st=r->wmi.mgmt_rx_last_status;last_fc=r->wmi.mgmt_rx_last_fc;
    for(unsigned i=0;i<copied;i++) {
        const struct gww_bss *b=&r->wmi.bss[i];
        gwq_copy(snap[i].bssid,b->bssid,6);
        unsigned sl=b->ssid_len>32u?32u:b->ssid_len;
        snap[i].ssid_len=(uint8_t)sl;
        for(unsigned j=0;j<sl;j++){uint8_t ch=b->ssid[j];snap[i].ssid[j]=(ch>=0x20 && ch<=0x7e)?(char)ch:'?';}
        snap[i].ssid[sl]=0;
        snap[i].frequency=b->frequency;snap[i].beacon=b->beacon;snap[i].capability=b->capability;
        snap[i].rssi=b->rssi;snap[i].noise=b->noise;
    }
    IOLockUnlock(r->lock);
    IOLog("GIULIA WIFI BSS: source=%s count=%u shown=%u scan_id=%u status=%u\n",
        source?source:"unknown",count,copied,scan_id,scan_status);
    IOLog("GIULIA WIFI SCAN DIAG: ev=%u last=%u/%u mis=%u mgmt=%u bcn=%u drop=%u(r=%u) last=fc:0x%x,len:%u,ch:%u,freq:%u,snr:%u,rssi:%d,st:0x%x\n",
        scan_ev,last_ev,last_rsn,ev_mis,mgmt_ev,mgmt_bcn,mgmt_drop,mgmt_dr,last_fc,last_len,last_ch,last_freq,last_snr,last_rssi,last_st);
    for(unsigned i=0;i<ev_log_count;i++)
        IOLog("GIULIA WIFI SCAN EV[%u]: ev=0x%x reason=%u freq=%u req=0x%x id=0x%x vdev=%u\n",
            i,ev_log[i].event,ev_log[i].reason,ev_log[i].freq,ev_log[i].req_id,ev_log[i].scan_id,ev_log[i].vdev_id);
    for(unsigned i=0;i<copied;i++) {
        const char *name=snap[i].ssid_len?snap[i].ssid:"<hidden>";
        IOLog("GIULIA WIFI BSS: [%u] ch=%u freq=%u rssi=%d noise=%d bi=%u cap=0x%x bssid=%02x:%02x:%02x:%02x:%02x:%02x ssid=\"%s\"\n",
            i,gww_channel(snap[i].frequency),(unsigned)snap[i].frequency,(int)snap[i].rssi,(int)snap[i].noise,
            (unsigned)snap[i].beacon,(unsigned)snap[i].capability,
            (unsigned)snap[i].bssid[0],(unsigned)snap[i].bssid[1],(unsigned)snap[i].bssid[2],
            (unsigned)snap[i].bssid[3],(unsigned)snap[i].bssid[4],(unsigned)snap[i].bssid[5],name);
    }
}
static uint64_t gw_now(void *);
static int gt_port(void *,unsigned,unsigned);
static void gn_forget_profile(giulia_wifi_runtime *);
static const struct gww_bss *gn_choose(giulia_wifi_runtime *,const struct gwn_join *);
/* PBKDF2-HMAC-SHA1 for WPA2-PSK PMK derivation (IEEE 802.11i, 4096 rounds, 32 B DK).
 * Caller MUST NOT hold r->lock and MUST zero passphrase/out buffers on exit. */
static __attribute__((noinline)) int gw_pbkdf2_sha1(const uint8_t *pass,unsigned pass_len,
    const uint8_t *salt,unsigned salt_len,unsigned iterations,uint8_t out[32]) {
    if(!pass || pass_len<8u || pass_len>63u || !salt || !salt_len || salt_len>32u || !iterations || !out)return -1;
    uint8_t block[36],u[20],t[20],dk[40];
    int status=-1;
    gwq_copy(block,salt,salt_len);
    for(unsigned bi=1u;bi<=2u;bi++) {
        block[salt_len]=0;block[salt_len+1u]=0;block[salt_len+2u]=0;block[salt_len+3u]=(uint8_t)bi;
        if(gwr_crypto_hmac_sha1(NULL,pass,pass_len,block,(size_t)salt_len+4u,u))goto done;
        gwq_copy(t,u,20u);
        for(unsigned iter=1u;iter<iterations;iter++) {
            uint8_t next[20];
            if(gwr_crypto_hmac_sha1(NULL,pass,pass_len,u,20u,next)){gwn_clear(next,sizeof(next));goto done;}
            for(unsigned k=0;k<20u;k++){u[k]=next[k];t[k]^=next[k];}
            gwn_clear(next,sizeof(next));
        }
        gwq_copy(dk+(bi-1u)*20u,t,20u);
    }
    gwq_copy(out,dk,32u);
    status=0;
done:
    gwn_clear(block,sizeof(block));
    gwn_clear(u,sizeof(u));
    gwn_clear(t,sizeof(t));
    gwn_clear(dk,sizeof(dk));
    return status;
}
/* Whitespace-delimited syntax: wifi.join <ssid> [passphrase].
 * Enforces SSID 1..32 and optional passphrase 8..63 printable ASCII bytes. */
static __attribute__((noinline)) int gw_terminal_parse_join(const char *command,
    uint8_t ssid[32],unsigned *ssid_len,uint8_t pass[63],unsigned *pass_len,unsigned *has_pass) {
    if(!command || !ssid || !ssid_len || !pass || !pass_len || !has_pass)return -1;
    *ssid_len=0;*pass_len=0;*has_pass=0;
    if(strncmp(command,"wifi.join ",10))return -1;
    const char *p=command+10;
    while(*p==' ')p++;
    unsigned sl=0;
    while(*p && *p!=' ') {
        unsigned char c=(unsigned char)*p++;
        if(c<0x21u || c>0x7eu || sl>=32u){gwn_clear(ssid,32u);gwn_clear(pass,63u);return -1;}
        ssid[sl++]=(uint8_t)c;
    }
    if(!sl){gwn_clear(ssid,32u);gwn_clear(pass,63u);return -1;}
    while(*p==' ')p++;
    if(!*p){*ssid_len=sl;return 0;}
    unsigned pl=0;
    while(*p && *p!=' ') {
        unsigned char c=(unsigned char)*p++;
        if(c<0x21u || c>0x7eu || pl>=63u){gwn_clear(ssid,32u);gwn_clear(pass,63u);return -1;}
        pass[pl++]=(uint8_t)c;
    }
    while(*p==' ')p++;
    if(*p || pl<8u){gwn_clear(ssid,32u);gwn_clear(pass,63u);return -1;}
    *ssid_len=sl;*pass_len=pl;*has_pass=1u;
    return 0;
}
static int gw_terminal_bss_security(const struct gww_bss *b,unsigned has_pass,unsigned *security_out) {
    if(!b || !security_out || b->ie_bytes>GWW_IE_MAX)return 0;
    if(!has_pass) {
        if(b->capability&0x10u)return 0;
        *security_out=GWT_OPEN;return 1;
    }
    if(!(b->capability&0x10u))return 0;
    const uint8_t *ap_rsn=NULL;size_t ap_bytes=0;
    for(size_t at=0;at<b->ie_bytes;) {
        if(b->ie_bytes-at<2u || b->ie[at+1]>b->ie_bytes-at-2u)return 0;
        unsigned tag=b->ie[at],n=b->ie[at+1];
        if(tag==48u){if(ap_rsn)return 0;ap_rsn=b->ie+at;ap_bytes=n+2u;}
        at+=n+2u;
    }
    if(!ap_rsn)return 0;
    if(gwr_rsn_valid_secure(ap_rsn,ap_bytes,0u,0u,1u) || gwr_rsn_valid_secure(ap_rsn,ap_bytes,0u,0u,0u)) {
        *security_out=GWT_WPA2_CCMP;return 1;
    }
    if(gwr_rsn_valid_secure(ap_rsn,ap_bytes,0u,1u,2u)) {
        *security_out=GWT_WPA3_SAE;return 1;
    }
    return 0;
}
static int gw_terminal_pick_bss(const giulia_wifi_runtime *r,const uint8_t *ssid,unsigned ssid_len,
    unsigned has_pass,uint64_t now,unsigned *security_out) {
    if(!r || !ssid || !ssid_len || ssid_len>32u || !security_out || r->wmi.bss_count>GWW_BSS_MAX)return 0;
    const struct gww_bss *fresh_best=NULL,*stale_best=NULL;
    unsigned fresh_sec=0,stale_sec=0;
    for(unsigned i=0;i<r->wmi.bss_count;i++) {
        const struct gww_bss *b=&r->wmi.bss[i];
        struct gwt_channel channel;unsigned sec=0;
        if(b->ssid_len!=ssid_len || !gwt_equal(b->ssid,ssid,ssid_len))continue;
        if(gwt_channel_allowed(&r->wmi,b->frequency,&channel))continue;
        if(!gw_terminal_bss_security(b,has_pass,&sec))continue;
        int is_fresh=now>=b->timestamp && now-b->timestamp<=30000u;
        if(is_fresh) {
            if(!fresh_best || b->rssi>fresh_best->rssi){fresh_best=b;fresh_sec=sec;}
        } else {
            if(!stale_best || b->rssi>stale_best->rssi){stale_best=b;stale_sec=sec;}
        }
    }
    if(fresh_best){*security_out=fresh_sec;return 1;}
    if(stale_best){*security_out=stale_sec;return 1;}
    return 0;
}
static __attribute__((noinline)) void gw_terminal_log_link(giulia_wifi_runtime *r) {
    if(!r || !r->lock)return;
    if(!gw_lock_try(r->lock,200u)) {
        IOLog("GIULIA WIFI LINK: lock-busy timeout_ms=200\n");
        return;
    }
    unsigned phase=r->station.phase,err=r->station.error,st=r->station.status;
    unsigned peer_created=r->station.peer_created,peer_mapped=r->station.peer_mapped,authorized=r->station.authorized;
    unsigned rsn_started=r->rsn_started,rsn_state=r->rsn.phase;
    unsigned security=r->station.request.security,pmf=r->station.request.pmf;
    unsigned freq=r->station.request.bss.frequency;
    int rssi=r->station.request.bss.rssi;
    uint8_t bssid[6];gwq_copy(bssid,r->station.request.bss.bssid,6u);
    char ssid[33];unsigned sl=r->station.request.bss.ssid_len>32u?32u:r->station.request.bss.ssid_len;
    for(unsigned i=0;i<sl;i++){uint8_t ch=r->station.request.bss.ssid[i];ssid[i]=(ch>=0x20u && ch<=0x7eu)?(char)ch:'?';}
    ssid[sl]=0;
    unsigned net_result=r->net_result,net_status=r->net_status;
    unsigned tx_ok=r->dp.tx_packets,tx_err=r->net_tx_errors;
    unsigned rx_ok=r->dp.rx_packets,rx_drop=r->dp.rx_dropped+r->net_rx_drops;
    unsigned eapol_queued=r->eapol_queue.count;
    unsigned dp_active=r->dp.active,dp_queues=r->dp.queues,dp_tx_pending=r->dp.tx_pending;
    unsigned dp_peer_id=r->dp.peer_id,dp_peer_mapped=r->dp.peer_mapped,dp_authorized=r->dp.authorized;
    unsigned dp_error=r->dp.error,mapping_error=r->mapping_error;
    uint32_t drop_msdu=r->dp.rx_drop_msdu,drop_desc=r->dp.rx_drop_desc,drop_peer=r->dp.rx_drop_peer;
    uint32_t drop_unauth=r->dp.rx_drop_unauth,drop_crypto=r->dp.rx_drop_crypto;
    uint32_t htt_map=r->dp.htt_peer_map_cnt,htt_unmap=r->dp.htt_peer_unmap_cnt,htt_last=r->dp.last_htt_t2h_msg;
    IOLockUnlock(r->lock);
    IOLog("GIULIA WIFI LINK: phase=%u error=%u status=%u peer_created=%u peer_mapped=%u authorized=%u "
          "rsn_started=%u rsn_state=%u security=%u pmf=%u bssid=%02x:%02x:%02x:%02x:%02x:%02x ssid=\"%s\" "
          "ch=%u freq=%u rssi=%d net_result=%u net_status=%u tx_ok/tx_err=%u/%u rx_ok/rx_drop=%u/%u "
          "eapol_queued=%u dp_active=%u dp_queues=0x%x dp_tx_pending=%u dp_peer_id=%u dp_peer_mapped=%u "
          "dp_authorized=%u dp_error=%u mapping_error=%u\n",
        phase,err,st,peer_created,peer_mapped,authorized,
        rsn_started,rsn_state,security,pmf,
        (unsigned)bssid[0],(unsigned)bssid[1],(unsigned)bssid[2],
        (unsigned)bssid[3],(unsigned)bssid[4],(unsigned)bssid[5],
        sl?ssid:"<none>",
        gww_channel(freq),freq,rssi,net_result,net_status,
        tx_ok,tx_err,rx_ok,rx_drop,
        eapol_queued,dp_active,dp_queues,dp_tx_pending,
        dp_peer_id,dp_peer_mapped,dp_authorized,dp_error,mapping_error);
    IOLog("GIULIA WIFI LINK: rx_drop=msdu:%u,desc:%u,peer:%u,unauth:%u,crypto:%u htt_map=%u htt_unmap=%u htt_last=0x%x\n",
        drop_msdu,drop_desc,drop_peer,drop_unauth,drop_crypto,htt_map,htt_unmap,htt_last);
}
static __attribute__((noinline)) int gw_terminal_queue_leave(giulia_wifi_runtime *r) {
    if(!r || !r->lock)return 1;
    if(!gw_lock_try(r->lock,200u))return 3;
    int result=1;
    if(r->ready && r->powered && r->network_available && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)) {
        r->disconnect_pending=3u;r->idle_clean=0;
        gn_forget_profile(r);
        (void)gt_port(r,r->dp.peer_id,0);
        gwn_clear(&r->tx_queue,sizeof(r->tx_queue));
        result=0;
    }
    IOLockUnlock(r->lock);
    return result;
}
/* Queue association through the exact GWN_ASSOCIATE state-machine path.
 * Return: 0 queued, 1 not-ready, 2 busy, 3 lock-busy, 4 bss-not-found, 5 crypto-error, 6 bad-arg. */
static __attribute__((noinline)) int gw_terminal_queue_join(giulia_wifi_runtime *r,
    const uint8_t *ssid,unsigned ssid_len,const uint8_t *pass,unsigned pass_len,
    unsigned has_pass,unsigned *security_out) {
    if(security_out)*security_out=0;
    if(!r || !r->lock)return 1;
    if(!ssid || !ssid_len || ssid_len>32u || (has_pass && (!pass || pass_len<8u || pass_len>63u)))return 6;
    unsigned security=0;
    int result=1;
    if(!gw_lock_try(r->lock,200u))return 3;
    if(r->ready && r->powered && r->network_available && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)) {
        if(r->join_pending || r->disconnect_pending || r->scan_pending || r->wmi.scanning ||
           (r->station.phase!=GWT_IDLE && r->station.phase!=GWT_RUN))result=2;
        else if(!gw_terminal_pick_bss(r,ssid,ssid_len,has_pass,gw_now(r),&security))result=4;
        else result=0;
    }
    IOLockUnlock(r->lock);
    if(result)return result;
    struct gwn_join join;gwn_clear(&join,sizeof(join));
    join.security=security;join.ssid_bytes=ssid_len;gwq_copy(join.ssid,ssid,ssid_len);
    if(security==GWT_WPA2_CCMP) {
        if(gw_pbkdf2_sha1(pass,pass_len,ssid,ssid_len,4096u,join.pmk)){gwn_clear(&join,sizeof(join));return 5;}
        join.has_pmk=1u;
    } else if(security==GWT_WPA3_SAE) {
        gwq_copy(join.password,pass,pass_len);join.password_bytes=pass_len;
    }
    if(!gw_lock_try(r->lock,200u)){gwn_clear(&join,sizeof(join));return 3;}
    result=1;
    if(r->ready && r->powered && r->network_available && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)) {
        if(r->join_pending || r->disconnect_pending || r->scan_pending || r->wmi.scanning ||
           (r->station.phase!=GWT_IDLE && r->station.phase!=GWT_RUN))result=2;
        else if(r->wmi.bss_count>GWW_BSS_MAX)result=6;
        else {
            const struct gww_bss *peer=gn_choose(r,&join);
            r->join=join;r->join_automatic=0;r->retry_count=0;r->retry_at=0;r->idle_clean=0;
            r->assoc_trace_lines=0;r->assoc_trace_7001=0;
            r->join_pending=GWN_JOIN_SELECT;r->join_deadline=gw_now(r)+45000u;
            r->net_result=GWN_RESULT_PENDING;r->net_status=0;
            if(peer)(void)gwn_station_request(&r->join_request,&r->join,peer);
            if(security_out)*security_out=security;
            result=0;
        }
    }
    IOLockUnlock(r->lock);
    gwn_clear(&join,sizeof(join));
    return result;
}
extern "C" int giulia_wifi_terminal(const char *command) {
    int is_join=!strcmp(command,"wifi.join") || !strncmp(command,"wifi.join ",10);
    if(!is_join && strcmp(command,"wifi.start") && strcmp(command,"wifi.status") &&
       strcmp(command,"wifi.link") && strcmp(command,"wifi.leave") &&
       strcmp(command,"wifi.scan") && strcmp(command,"wifi.scan_passive") &&
       strcmp(command,"wifi.scan_24") && strcmp(command,"wifi.scan_24_all") &&
       strcmp(command,"wifi.scan_5g_uni1") && strcmp(command,"wifi.scan_5g_uni3") &&
       strcmp(command,"wifi.scan_5g_ch5180") && strcmp(command,"wifi.scan_5g_uni1_11a") &&
       strcmp(command,"wifi.scan_5g_uni3_11a") && strcmp(command,"wifi.scan_5g_hdr_only") &&
       strcmp(command,"wifi.scan_5g_cap500") && strcmp(command,"wifi.scan_5g_all") &&
       strcmp(command,"wifi.scan_dual") && strcmp(command,"wifi.chan_list_full") &&
       strcmp(command,"wifi.bss"))return 0;
    int enabled=0;PE_parse_boot_argn("giulia_debug",&enabled,sizeof(enabled));
    if(enabled!=1){IOLog("GIULIA WIFI: terminal control requires giulia_debug=1\n");return 1;}
    if(!strcmp(command,"wifi.start")) {
        __atomic_store_n(&gw_terminal_go,1u,__ATOMIC_RELEASE);
        IOLog("GIULIA WIFI: terminal command=%s start_requested=%u waiting=%u\n",command,
            __atomic_load_n(&gw_terminal_go,__ATOMIC_ACQUIRE),__atomic_load_n(&gw_terminal_waiting,__ATOMIC_ACQUIRE));
        return 1;
    }
    if(!strcmp(command,"wifi.status")) {
        IOLog("GIULIA WIFI: terminal command=%s start_requested=%u waiting=%u\n",command,
            __atomic_load_n(&gw_terminal_go,__ATOMIC_ACQUIRE),__atomic_load_n(&gw_terminal_waiting,__ATOMIC_ACQUIRE));
        giulia_wifi_runtime *r=gw_terminal_acquire();
        if(r) {
            unsigned ready,powered,stage,err,scanning,pending,bss,scan_st,tx_err,rx_drop;
            unsigned ev,lev,lrsn,mis,mgmt,bcn,drop,dr,llen,lfreq,lch,lsnr,lst,lfc;
            int lrssi;uint32_t scan_id;
            if(!gw_lock_try(r->lock,200u)) {
                IOLog("GIULIA WIFI STATUS: lock-busy timeout_ms=200\n");
                gw_terminal_release();
                return 1;
            }
            ready=r->ready;powered=r->powered;stage=r->stage;err=r->error;
            scanning=r->wmi.scanning;pending=r->scan_pending;bss=r->wmi.bss_count;
            scan_id=r->wmi.scan_id;scan_st=r->wmi.scan_status;
            tx_err=r->net_tx_errors;rx_drop=r->net_rx_drops;
            ev=r->wmi.scan_events;lev=r->wmi.last_scan_event;lrsn=r->wmi.last_scan_reason;mis=r->wmi.scan_event_mismatches;
            mgmt=r->wmi.mgmt_rx_events;bcn=r->wmi.mgmt_rx_beacons;drop=r->wmi.mgmt_rx_drops;dr=r->wmi.mgmt_rx_drop_reason;
            llen=r->wmi.mgmt_rx_last_len;lfreq=r->wmi.mgmt_rx_last_freq;lch=r->wmi.mgmt_rx_last_chan;
            lsnr=r->wmi.mgmt_rx_last_snr;lrssi=r->wmi.mgmt_rx_last_rssi;lst=r->wmi.mgmt_rx_last_status;lfc=r->wmi.mgmt_rx_last_fc;
            IOLockUnlock(r->lock);
            IOLog("GIULIA WIFI STATUS: ready=%u powered=%u stage=%u err=%u scanning=%u pending=%u bss=%u scan_id=%u scan_st=%u tx_err=%u rx_drop=%u uc_open=%u uc_req=%u\n",
                ready,powered,stage,err,scanning,pending,bss,scan_id,scan_st,tx_err,rx_drop,gw_uc_open_count(),gw_uc_req_count());
            if(ev || mgmt)IOLog("GIULIA WIFI SCAN DIAG: ev=%u last=%u/%u mis=%u mgmt=%u bcn=%u drop=%u(r=%u) last=fc:0x%x,len:%u,ch:%u,freq:%u,snr:%u,rssi:%d,st:0x%x\n",
                ev,lev,lrsn,mis,mgmt,bcn,drop,dr,lfc,llen,lch,lfreq,lsnr,lrssi,lst);
            gw_terminal_release();
        }
        return 1;
    }
    giulia_wifi_runtime *r=gw_terminal_acquire();
    if(!r){IOLog("GIULIA WIFI: terminal command=%s unavailable (no active runtime)\n",is_join?"wifi.join":command);return 1;}
    if(!strcmp(command,"wifi.link")) {
        gw_terminal_log_link(r);
    } else if(!strcmp(command,"wifi.leave")) {
        int qres=gw_terminal_queue_leave(r);
        IOLog("GIULIA WIFI: terminal command=wifi.leave result=%d (%s)\n",qres,
            qres==0?"queued":qres==3?"lock-busy":"not-ready");
    } else if(is_join) {
        uint8_t ssid[32],pass[63];unsigned ssid_len=0,pass_len=0,has_pass=0,sec=0;
        gwn_clear(ssid,sizeof(ssid));gwn_clear(pass,sizeof(pass));
        if(gw_terminal_parse_join(command,ssid,&ssid_len,pass,&pass_len,&has_pass)) {
            IOLog("GIULIA WIFI: terminal command=wifi.join result=6 (bad-arg: usage wifi.join <ssid> [passphrase])\n");
        } else {
            int qres=gw_terminal_queue_join(r,ssid,ssid_len,pass,pass_len,has_pass,&sec);
            char safe_ssid[33];
            for(unsigned i=0;i<ssid_len;i++){uint8_t ch=ssid[i];safe_ssid[i]=(ch>=0x20u && ch<=0x7eu)?(char)ch:'?';}
            safe_ssid[ssid_len]=0;
            IOLog("GIULIA WIFI: terminal command=wifi.join ssid=\"%s\" sec=%u has_pass=%u result=%d (%s)\n",
                safe_ssid,sec,has_pass,qres,
                qres==0?"queued":qres==2?"busy":qres==3?"lock-busy":qres==4?"bss-not-found":qres==5?"crypto-error":qres==6?"bad-arg":"not-ready");
            gwn_clear(safe_ssid,sizeof(safe_ssid));
        }
        gwn_clear(pass,sizeof(pass));
        gwn_clear(ssid,sizeof(ssid));
    } else if(!strcmp(command,"wifi.bss")) {
        gw_log_bss_snapshot(r,"terminal");
    } else if(!strcmp(command,"wifi.chan_list_full")) {
        int qres=gw_terminal_queue_chan_list_full(r);
        IOLog("GIULIA WIFI: terminal command=%s result=%d (%s)\n",command,qres,
            qres==0?"queued":qres==2?"busy":qres==3?"lock-busy":"not-ready");
    } else {
        static const struct { const char *cmd; unsigned active,band; const char *label; } scan_cmds[]={
            {"wifi.scan_24",0u,1u,"2.4"},
            {"wifi.scan_24_all",0u,2u,"2.4-all"},
            {"wifi.scan_5g_uni1",0u,3u,"5g-uni1"},
            {"wifi.scan_5g_uni3",0u,4u,"5g-uni3"},
            {"wifi.scan_5g_ch5180",0u,5u,"5g-ch5180"},
            {"wifi.scan_5g_uni1_11a",0u,6u,"5g-uni1-11a"},
            {"wifi.scan_5g_uni3_11a",0u,7u,"5g-uni3-11a"},
            {"wifi.scan_5g_hdr_only",0u,8u,"5g-hdr-only"},
            {"wifi.scan_5g_cap500",0u,9u,"5g-cap500"},
            {"wifi.scan_5g_all",0u,10u,"5g-all"},
            {"wifi.scan_dual",0u,11u,"dual"},
        };
        int handled=0;
        for(unsigned i=0;i<sizeof(scan_cmds)/sizeof(scan_cmds[0]);i++) {
            if(!strcmp(command,scan_cmds[i].cmd)) {
                int qres=gw_terminal_queue_scan_band(r,scan_cmds[i].active,scan_cmds[i].band);
                IOLog("GIULIA WIFI: terminal command=%s active=%u band=%s result=%d (%s)\n",
                    command,scan_cmds[i].active,scan_cmds[i].label,qres,
                    qres==0?"queued":qres==2?"busy":qres==3?"lock-busy":"not-ready");
                handled=1;break;
            }
        }
        if(!handled) {
            unsigned active=!strcmp(command,"wifi.scan")?1u:0u;
            int qres=gw_terminal_queue_scan(r,active);
            IOLog("GIULIA WIFI: terminal command=%s active=%u result=%d (%s)\n",
                command,active,qres,qres==0?"queued":qres==2?"busy":qres==3?"lock-busy":"not-ready");
        }
    }
    gw_terminal_release();
    return 1;
}
class IONetworkController : public IOService { OSDeclareDefaultStructors(IONetworkController); };
OSDefineMetaClassAndStructors(IONetworkController,IOService);
class IO80211Interface : public IOService { OSDeclareDefaultStructors(IO80211Interface); };
OSDefineMetaClassAndStructors(IO80211Interface,IOService);
class IO80211Controller : public IONetworkController {
    OSDeclareDefaultStructors(IO80211Controller);
public:
    struct giulia_wifi_runtime *r;
    bool start(IOService *) APPLE_KEXT_OVERRIDE;
    void stop(IOService *) APPLE_KEXT_OVERRIDE;
    void free(void) APPLE_KEXT_OVERRIDE;
    IOReturn query(const struct gwi_request &,void *,size_t *,struct gwi_cursor *);
    bool publishInterface();
};
OSDefineMetaClassAndStructors(IO80211Controller,IONetworkController);
static vm_offset_t gw_map_region(giulia_wifi_runtime *r,unsigned id) {
    uint64_t physical=0;size_t bytes=0;
    if(!r || !gwmap_resource(id,r->pci.bar_base,r->pci.bar_bytes,&physical,&bytes))return 0;
    if(r->mmio_maps[id]) {
#if GIULIA_PLATFORM_BROKER_ENABLED
        if(id==GWMAP_IPCC && !gpr_global_legacy_ipcc_owns(1u,r))return 0;
#endif
        return r->mmio_maps[id]->getVirtualAddress();
    }
    /* The lease covers the complete mapping lifetime, including the interval
     * before QMP open and after its successful close. */
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(id==GWMAP_IPCC && !gpr_global_legacy_ipcc_claim(1u,r))return 0;
#endif
    IOMemoryDescriptor *memory=IOMemoryDescriptor::withPhysicalAddress(physical,bytes,kIODirectionInOut);
    if(!memory) {
#if GIULIA_PLATFORM_BROKER_ENABLED
        if(id==GWMAP_IPCC)(void)gpr_global_legacy_ipcc_release(1u,r);
#endif
        return 0;
    }
    IOMemoryMap *mapping=memory->map(kIOMapInhibitCache);
    uintptr_t address=mapping?(uintptr_t)mapping->getVirtualAddress():0;
    if(!mapping || mapping->getLength()<bytes || !address || bytes>UINTPTR_MAX-address) {
        OSSafeReleaseNULL(mapping);memory->release();
#if GIULIA_PLATFORM_BROKER_ENABLED
        if(id==GWMAP_IPCC)(void)gpr_global_legacy_ipcc_release(1u,r);
#endif
        return 0;
    }
    r->mmio_memory[id]=memory;r->mmio_maps[id]=mapping;return (vm_offset_t)address;
}
static void gw_unmap_regions(giulia_wifi_runtime *r) {
    if(r->quarantine || r->mhi.quarantined || r->translation.quarantined)return;
    for(unsigned i=GWMAP_REGIONS;i>0;i--) {
        unsigned id=i-1;
        /* A pending/uncertain mailbox still refers to these exact mappings. */
        if(r->qmp_retained && (id==GWMAP_QMP || id==GWMAP_IPCC))continue;
        OSSafeReleaseNULL(r->mmio_maps[id]);OSSafeReleaseNULL(r->mmio_memory[id]);
#if GIULIA_PLATFORM_BROKER_ENABLED
        if(id==GWMAP_IPCC)(void)gpr_global_legacy_ipcc_release(1u,r);
#endif
    }
    r->root=r->config=r->parf=r->smmu=r->bar=0;
    for(unsigned i=0;i<GWL_REGIONS;i++)r->link_maps[i]=0;
}
static vm_offset_t gw_register(giulia_wifi_runtime *r,unsigned id,size_t offset) {
    uint64_t physical=0;size_t bytes=0;uintptr_t address=0;
    if(!r || !gwmap_resource(id,r->pci.bar_base,r->pci.bar_bytes,&physical,&bytes) ||
       !r->mmio_maps[id] || !gwmap_access((uintptr_t)r->mmio_maps[id]->getVirtualAddress(),bytes,offset,4,&address)) {
        if(r)r->mapping_error=1;return 0;
    }
    return (vm_offset_t)address;
}
static uint32_t gr32(vm_offset_t base,unsigned offset) {
    uint32_t n=*(volatile uint32_t *)(base+offset);__asm__ volatile("dmb oshld" ::: "memory");return n;
}
static void gw32(vm_offset_t base,unsigned offset,uint32_t n) {
    *(volatile uint32_t *)(base+offset)=n;__asm__ volatile("dsb oshst" ::: "memory");
}
static uint32_t gw_read_region(giulia_wifi_runtime *r,unsigned id,size_t offset) {
    vm_offset_t address=gw_register(r,id,offset);return address?gr32(address,0):0xffffffffu;
}
static void gw_write_region(giulia_wifi_runtime *r,unsigned id,size_t offset,uint32_t value) {
    vm_offset_t address=gw_register(r,id,offset);if(address)gw32(address,0,value);
}
static void gw_delay(void *,unsigned us) {if(us>=1000)IOSleep((us+999)/1000);else if(us)IODelay(us);}
static uint64_t gw_now(void *) {uint64_t ns=0;absolutetime_to_nanoseconds(mach_absolute_time(),&ns);return ns/1000000;}
static uint32_t gl_read(void *v,unsigned region,unsigned offset) {
    return gw_read_region((giulia_wifi_runtime *)v,region,offset);
}
static void gl_write(void *v,unsigned region,unsigned offset,uint32_t value) {
    gw_write_region((giulia_wifi_runtime *)v,region,offset,value);
}
static void gl_log(void *v,const char *name,uint64_t address,uint32_t value,uint32_t mask,uint32_t expected) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    const char *result=!mask?"sample":value==0xffffffffu?"invalid":(value&mask)==expected?"pass":"FAIL";
    IOLog("GIULIA XNU PCIE: +%llu ms step=%u %s %s addr=0x%llx value=0x%x mask=0x%x expected=0x%x\n",
        (unsigned long long)(gw_now(NULL)-r->link_started),r->link_state.stage,name,result,
        (unsigned long long)address,value,mask,expected);
}
static int gw_xnu_link(giulia_wifi_runtime *r) {
    IOLog("GIULIA WIFI: XNU PCIe link worker starting after ExitBootServices; handoff=prepared\n");
    r->link_started=gw_now(NULL);
    for(unsigned i=0;i<GWL_REGIONS;i++) {
        r->link_maps[i]=gw_map_region(r,i);
        if(!r->link_maps[i]){IOLog("GIULIA XNU PCIE: mapping failed region=%u pa=0x%llx\n",i,(unsigned long long)gwl_bases[i]);return GWL_ARGUMENT;}
    }
    r->root=r->link_maps[GWL_ROOT];r->config=r->link_maps[GWL_CFG];r->parf=r->link_maps[GWL_PARF];
    struct gwl_io io={r,gl_read,gl_write,gw_delay,gl_log};
    int error=gwl_train(&io,&r->link_state);
    IOLog("GIULIA XNU PCIE: result=%d stage=%u polls=%u elapsed_ms=%llu elbi=0x%x link=0x%x endpoint=0x%x resources=retained error_name=%s\n",
        error,r->link_state.stage,r->link_state.polls,(unsigned long long)(gw_now(NULL)-r->link_started),
        r->link_state.elbi,r->link_state.link,r->link_state.device,gwl_error_name((unsigned)error));
    return error;
}
static uint32_t gp_read(void *v,unsigned space,unsigned offset) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    unsigned id=space==GWP_ENDPOINT?GWMAP_CFG:space==GWP_ROOT||space==GWP_ATU?GWMAP_ROOT:GWMAP_PARF;
    if(space>GWP_PARF){r->mapping_error=1;return 0xffffffffu;}
    uint32_t value=gw_read_region(r,id,(size_t)offset+(space==GWP_ATU?0x1000u:0u));
    if((r->stage==2 || r->stage==3) && r->pci_trace++<256)
        IOLog("GIULIA PCI: read space=%u offset=0x%x value=0x%x operation=%s\n",space,offset,value,r->operation);
    return value;
}
static void gp_write(void *v,unsigned space,unsigned offset,uint32_t n) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    unsigned id=space==GWP_ENDPOINT?GWMAP_CFG:space==GWP_ROOT||space==GWP_ATU?GWMAP_ROOT:GWMAP_PARF;
    if(space>GWP_PARF){r->mapping_error=1;return;}
    gw_write_region(r,id,(size_t)offset+(space==GWP_ATU?0x1000u:0u),n);
    if((r->stage==2 || r->stage==3) && r->pci_trace++<256)
        IOLog("GIULIA PCI: write space=%u offset=0x%x value=0x%x operation=%s\n",space,offset,n,r->operation);
}
static uint32_t gs_read(void *v,unsigned offset){
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;uint32_t value=gw_read_region(r,GWMAP_SMMU,offset);
    if(!r->smmu_seen || offset!=r->smmu_last_offset || value!=r->smmu_last_value)
        IOLog("GIULIA SMMU: read pa=0x%x value=0x%x operation=%s error=%u cb=%u\n",
            0x15000000+offset,value,r->operation,r->translation.error,r->translation.cb);
    r->smmu_seen=1;r->smmu_last_offset=offset;r->smmu_last_value=value;return value;
}
static void gs_write(void *v,unsigned offset,uint32_t n){
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    IOLog("GIULIA SMMU: write-request pa=0x%x value=0x%x operation=%s error=%u cb=%u failed_reg=0x%x actual=0x%x expected=0x%x\n",
        0x15000000+offset,n,r->operation,r->translation.error,r->translation.cb,
        r->translation.check_offset,r->translation.check_value,r->translation.check_expected);
    if(r->debug_wait)IOSleep(10); /* Let the attached USB worker drain the pre-store record. */
    gw_write_region(r,GWMAP_SMMU,offset,n);
}
static int gs_idle(void *v){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;uint32_t n=gw_read_region(r,GWMAP_CFG,4);return n!=0xffffffffu&&!(n&4);}
static int gs_owned(void *v,uint64_t pa,size_t n){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    return (pa==r->arena_pa&&n==GW_ARENA_BYTES)||(pa==r->table_pa&&n==0x4000);}
/* CPU mappings for the arena/tables inhibit caching. The SMMU page walker
 * reads the same physical allocation. Barriers also constrain compiler loads. */
static void gs_clean(void *,void *,size_t){__asm__ volatile("dsb sy" ::: "memory");}
static int gm_ready(void *v,uint64_t pa,size_t n){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    size_t offset=0;return !r->mapping_error && gwmap_dma_from_iova(&r->dma,pa,n,&offset) &&
        r->sid.changed && r->msi.changed && gws_live(&r->sio,&r->translation);}
static void gw_dma_snapshot(giulia_wifi_runtime *r,const char *checkpoint) {
    if(!r->translation.active)return;
    unsigned cb=gws_cb(r->translation.cb);
    IOLog("GIULIA DMA: checkpoint=%s cb=%u fsr=0x%x far_hi=0x%x far_lo=0x%x fsynr0=0x%x fsynr1=0x%x cb_sid=0x%x\n",
        checkpoint,r->translation.cb,gw_read_region(r,GWMAP_SMMU,cb+0x58),gw_read_region(r,GWMAP_SMMU,cb+0x64),
        gw_read_region(r,GWMAP_SMMU,cb+0x60),gw_read_region(r,GWMAP_SMMU,cb+0x68),gw_read_region(r,GWMAP_SMMU,cb+0x6c),
        gw_read_region(r,GWMAP_SMMU,0x1400+4*r->translation.cb));
    IOLog("GIULIA DMA: checkpoint=%s root_command=0x%x aer_uncorrectable=0x%x aer_correctable=0x%x tlp=0x%x,0x%x,0x%x,0x%x\n",
        checkpoint,gw_read_region(r,GWMAP_ROOT,4),gw_read_region(r,GWMAP_ROOT,0x104),gw_read_region(r,GWMAP_ROOT,0x110),
        gw_read_region(r,GWMAP_ROOT,0x11c),gw_read_region(r,GWMAP_ROOT,0x120),gw_read_region(r,GWMAP_ROOT,0x124),gw_read_region(r,GWMAP_ROOT,0x128));
}
static int gm_master(void *v,int on){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    int ready=!on||gm_ready(v,GW_IOVA,GW_ARENA_BYTES);
    IOLog("GIULIA MHI: bus-master request=%d dma_ready=%d iova=0x%llx arena_pa=0x%llx\n",on,ready,
        (unsigned long long)GW_IOVA,(unsigned long long)r->arena_pa);
    if(on)gw_dma_snapshot(r,"before-master");
    int ok=gwp_master(&r->pio,&r->pci,on,ready);
    IOLog("GIULIA MHI: bus-master request=%d result=%d command=0x%x root_command=0x%x\n",
        on,ok,gw_read_region(r,GWMAP_CFG,4),gw_read_region(r,GWMAP_ROOT,4));return ok;}
static uint32_t gm_read(void *v,uint32_t o){
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(o>GWMAP_BAR_DIRECT_BYTES-4){r->mapping_error=1;return 0xffffffffu;}
    uint32_t value=gw_read_region(r,GWMAP_BAR,o);
    if(r->stage==4 && (!r->mhi_seen || o!=r->mhi_last_offset || value!=r->mhi_last_value))
        IOLog("GIULIA MHI: read offset=0x%x value=0x%x stage=%u operation=%s\n",o,value,r->mhi.stage,r->operation);
    r->mhi_seen=1;r->mhi_last_offset=o;r->mhi_last_value=value;return value;
}
static void gm_write(void *v,uint32_t o,uint32_t n){
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(o>GWMAP_BAR_DIRECT_BYTES-4){r->mapping_error=1;return;}
    if(r->stage==4)IOLog("GIULIA MHI: write-request offset=0x%x value=0x%x stage=%u operation=%s\n",o,n,r->mhi.stage,r->operation);
    if(r->stage==4 && r->debug_wait)IOSleep(10);
    gw_write_region(r,GWMAP_BAR,o,n);
}
static void gm_sync(void *v,size_t offset,size_t bytes,int to_device){
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    size_t absolute=0;
    if(!gwmap_dma_slice_offset(GWMAP_DMA_MHI,offset,bytes,&absolute) ||
       !gwmap_dma_at(&r->dma,absolute,bytes,NULL,NULL,NULL)){r->mapping_error=1;return;}
    __asm__ volatile("dsb sy" ::: "memory");
    if(r->stage==4 && bytes>=GWM_FIRMWARE)
        IOLog("GIULIA MHI: DMA byte-access preparation complete offset=0x%lx bytes=0x%lx to_device=%d\n",
            (unsigned long)offset,(unsigned long)bytes,to_device);
}
static void gc_sync(void *v,size_t offset,size_t bytes,int) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;size_t absolute=0;
    if(!gwmap_dma_slice_offset(GWMAP_DMA_CE,offset,bytes,&absolute) ||
       !gwmap_dma_at(&r->dma,absolute,bytes,NULL,NULL,NULL)){r->mapping_error=1;return;}
    __asm__ volatile("dsb sy" ::: "memory");
}
static int gm_verify(void *v,const void *data,size_t n,unsigned major){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;struct gwf_asset a;
    return gwf_main(&r->firmware,major,&a)&&a.bytes==n&&a.data==data;}
static void gm_receive(void *v,const void *p,size_t n){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;(void)gwq_receive(&r->qmi,&r->qio,p,n);}
static void gm_state_log(void *v,unsigned ring,unsigned code,uint32_t status) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    IOLog("GIULIA MHI: state_ev ring=%u code=0x%x status=0x%x ee=0x%x\n",
        ring,code,status,r?r->mhi.ee:0u);
    if(code==0xff || code==0)IOSleep(20);
}
static int gq_send(void *v,const void *p,size_t n){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(r->mapping_error || __atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE))return 1;
    /* May run from the RX callback to acknowledge QRTR. Do not reenter MHI
     * polling before its current event has been retired. */
    const uint8_t *wire=(const uint8_t *)p;
    if(n>=39 && gwq_u32(wire)==1 && gwq_u32(wire+4)==1 && !wire[32]) {
        unsigned message=gwq_u16(wire+35);size_t bytes=gwq_u16(wire+37),z=0;
        if(bytes<=n-39 && (message==0x36 || message==0x3c)) {
            const uint8_t *field=gwq_field(wire+39,bytes,1,&z);
            if(message==0x36 && field && z && field[0]<=GWQ_SEGMENTS && z==1u+17u*field[0]) {
                IOLog("GIULIA QMI: memory-response count=%u\n",field[0]);
                for(unsigned i=0;i<field[0];i++) {
                    const uint8_t *entry=field+1+17*i;
                    IOLog("GIULIA QMI: memory-response index=%u type=%u bytes=%u iova=0x%llx\n",
                        i,gwq_u32(entry+12),gwq_u32(entry+8),(unsigned long long)gwq_u64(entry));
                }
            } else if(message==0x3c && field && z==8) {
                uint64_t address=gwq_u64(field);
                const uint8_t *length=gwq_field(wire+39,bytes,2,&z);
                if(length && z==4)IOLog("GIULIA QMI: M3-info iova=0x%llx bytes=%u\n",
                    (unsigned long long)address,gwq_u32(length));
            }
        }
    }
    return gwm_send(&r->mio,&r->mhi,p,n)!=GWM_OK;}
static int gq_pump(void *v,unsigned us){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(r->mapping_error || __atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE))return 1;
    int e=gwm_poll(&r->mio,&r->mhi,128);gw_delay(v,us);return e || r->qmi.error || r->mapping_error;}
static int gq_allocate(void *v,size_t n,uint64_t *pa,void **va){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    uintptr_t cpu=0;uint64_t physical=0,iova=0;
    if(!pa || !va || !gwmap_dma_allocate(&r->dma,n,0x4000,&cpu,&physical,&iova)) {
        IOLog("GIULIA QMI: allocation failed bytes=0x%lx offset=0x%lx arena=0x%x\n",
            (unsigned long)n,(unsigned long)r->dma.allocated,(unsigned)GW_ARENA_BYTES);return 1;
    }
    *pa=iova;*va=(void *)cpu;return 0;}
static void gq_clean(void *v,const void *p,size_t bytes){
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;size_t offset=0;
    if(!gwmap_dma_from_cpu(&r->dma,(uintptr_t)p,bytes,&offset) || offset<GW_ALLOC_START ||
       offset>r->dma.allocated || bytes>r->dma.allocated-offset){r->mapping_error=1;return;}
    __asm__ volatile("dsb sy" ::: "memory");}
static int gq_asset(void *v,unsigned kind,unsigned major,uint32_t chip,uint32_t board,const void **data,size_t *n){
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;struct gwf_asset a;
    int ok=kind==GWQ_REGDB?gwf_get(&r->firmware,"kiwi/regdb.bin",&a):kind==GWQ_BOARD?gwf_board(&r->firmware,chip,board,&a):gwf_phy(&r->firmware,major,&a);
    if(!ok)return 1;*data=a.data;*n=a.bytes;return 0;}
static uint32_t gqp_read(void *v,uint32_t offset) {
    return gw_read_region((giulia_wifi_runtime *)v,GWMAP_QMP,offset);
}
static void gqp_write(void *v,uint32_t offset,uint32_t value) {
    gw_write_region((giulia_wifi_runtime *)v,GWMAP_QMP,offset,value);
}
static void gqp_barrier(void *){__asm__ volatile("dsb sy" ::: "memory");}
static void gqp_kick(void *v) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    IOLog("GIULIA QMP: doorbell pa=0x%x value=0 phase=%u pending=%u\n",
        QPT_DOORBELL_PA,gw_qmp.state.phase,gw_qmp.state.pending);
    if(r->debug_wait)IOSleep(10);
    gw_write_region(r,GWMAP_IPCC,0x0c,0); /* APSS IPCC_SEND_ID; never read RECV_ID. */
}
static uint64_t gqp_now(void *){return gw_now(NULL)*1000u;}
static int gqp_claim(void *v,const void *owner) {
    (void)v;
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(!gpr_global_legacy_ipcc_owns(1u,v))return 0;
#endif
    const void *expected=NULL;
    if(!__atomic_compare_exchange_n(&gw_qmp.lease,&expected,owner,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return 0;
#if GIULIA_PLATFORM_BROKER_ENABLED
    const struct gpr_key key={GPR_QMP,0,0,0,UINT64_C(0x0c300000),UINT64_C(0x400)};
    if(gpr_global_claim(&key,v,1,0,0,&gw_qmp.platform_token)!=GPR_OK) {
        expected=owner;(void)__atomic_compare_exchange_n(&gw_qmp.lease,&expected,(const void *)NULL,
            0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);return 0;
    }
    __atomic_store_n(&gw_qmp.platform_lease,owner,__ATOMIC_RELEASE);
#endif
    return 1;
}
static int gqp_owns(void *v,const void *owner)
{
    (void)v;
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(!gpr_global_legacy_ipcc_owns(1u,v))return 0;
#endif
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(__atomic_load_n(&gw_qmp.platform_lease,__ATOMIC_ACQUIRE)!=owner ||
       !gpr_global_owns(&gw_qmp.platform_token,v,1))return 0;
#endif
    return __atomic_load_n(&gw_qmp.lease,__ATOMIC_ACQUIRE)==owner;
}
static void gqp_release(void *v,const void *owner) {
    (void)v;
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(__atomic_load_n(&gw_qmp.platform_lease,__ATOMIC_ACQUIRE)!=owner)return;
    if(gpr_global_release(&gw_qmp.platform_token,v,1)!=GPR_OK) {
        ((giulia_wifi_runtime *)v)->quarantine=1;return;
    }
    __atomic_store_n(&gw_qmp.platform_lease,(const void *)NULL,__ATOMIC_RELEASE);
#endif
    const void *expected=owner;
    (void)__atomic_compare_exchange_n(&gw_qmp.lease,&expected,(const void *)NULL,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static struct qpt_io gqp_io(giulia_wifi_runtime *r)
{return (struct qpt_io){r,QPT_MSGRAM_BYTES,gqp_read,gqp_write,gqp_barrier,gqp_kick,gqp_now,gw_delay,gqp_claim,gqp_owns,gqp_release};}
static void gqp_drop_owner(giulia_wifi_runtime *r) {
    /* Clear aliases before publishing availability to the next provider. */
    gw_qmp.ram=gw_qmp.ipcc=0;
    giulia_wifi_runtime *expected=r;
    (void)__atomic_compare_exchange_n(&gw_qmp.owner,&expected,(giulia_wifi_runtime *)NULL,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static __attribute__((noinline)) int gq_power(void *v,const struct gwq_pmu_param *params,unsigned count) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(!giulia_platform_qmp_available()) {
        IOLog("GIULIA QMP: GPU firmware handoff retains uncertain channel; refusing WLAN QMP reuse\n");
        return QPT_OWNER_LOST;
    }
#endif
    if(!count)return 0;
    if(!params || count>16)return -2;
    struct gw_qmp_scratch { struct qpp_entry entries[16]; struct qpp_plan plan; };
    struct gw_qmp_scratch *sc=(struct gw_qmp_scratch *)IOMallocZeroData(sizeof(*sc));
    if(!sc)return -5;
    int ret=0;
    for(unsigned i=0;i<count;i++) {
        for(unsigned j=0;j<32;j++)sc->entries[i].name[j]=params[i].pin_name[j];
        sc->entries[i].wake_valid=params[i].wake_valid;sc->entries[i].wake_mv=params[i].wake_mv;
        sc->entries[i].sleep_valid=params[i].sleep_valid;sc->entries[i].sleep_mv=params[i].sleep_mv;
    }
    int error=qpp_make(sc->entries,count,&sc->plan);
    IOLog("GIULIA QMP: PMU plan result=%d count=%u commands=%u bad_entry=%u bad_rail=%u\n",
        error,count,sc->plan.command_count,sc->plan.bad_entry,sc->plan.bad_rail);
    if(error){ret=100+error;goto out;}
    if(!sc->plan.command_count)goto out;
    {
        giulia_wifi_runtime *expected=NULL;
        if(!__atomic_compare_exchange_n(&gw_qmp.owner,&expected,r,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){ret=QPT_BUSY;goto out;}
    }
    gw_qmp.ram=gw_map_region(r,GWMAP_QMP);
    gw_qmp.ipcc=gw_map_region(r,GWMAP_IPCC);
    if(!gw_qmp.ram || !gw_qmp.ipcc) {gqp_drop_owner(r);ret=-3;goto out;}
    {
        struct qpt_io io=gqp_io(r);
        error=qpt_open(&io,&gw_qmp.state);
        IOLog("GIULIA QMP: open result=%d phase=%u offset=0x%x size=0x%x last_reg=0x%x value=0x%x\n",
            error,gw_qmp.state.phase,gw_qmp.state.offset,gw_qmp.state.size,gw_qmp.state.last_offset,gw_qmp.state.last_value);
        if(error) {if(!gw_qmp.state.leased && !gw_qmp.state.owned)gqp_drop_owner(r);ret=error;goto out;}
        for(unsigned i=0;i<sc->plan.command_count;i++) {
            const struct qpp_command *command=qpp_get_command(&sc->plan,i);
            if(!command){ret=-4;goto out;}
            IOLog("GIULIA QMP: send index=%u pdc=%s resource=%s parameter=%s mv=%u bytes=%u\n",
                i,qpp_pdc(command->rail),qpp_resource(command->rail),command->sleep?"dwnval":"upval",command->mv,QPP_COMMAND_BYTES);
            error=qpt_send(&io,&gw_qmp.state,command->words,QPP_COMMAND_BYTES);
            IOLog("GIULIA QMP: send index=%u result=%d pending=%u phase=%u elapsed_us=%llu last_reg=0x%x value=0x%x\n",
                i,error,gw_qmp.state.pending,gw_qmp.state.phase,(unsigned long long)gw_qmp.state.wait_elapsed_us,
                gw_qmp.state.last_offset,gw_qmp.state.last_value);
            if(error){ret=error;goto out;}
        }
        IOLog("GIULIA QMP: PMU commands consumed=%u; voltage readback not provided by QMP\n",sc->plan.command_count);
        /* The voltage vote survives channel close. Release the acknowledged
         * mailbox session now so modem/audio can use AOP while Wi-Fi stays up. */
        error=qpt_close(&io,&gw_qmp.state);
        IOLog("GIULIA QMP: PMU session close result=%d phase=%u pending=%u\n",
            error,gw_qmp.state.phase,gw_qmp.state.pending);
        if(error || __atomic_load_n(&gw_qmp.lease,__ATOMIC_ACQUIRE)) {
            r->qmp_retained=1;ret=error?error:QPT_OWNER_LOST;goto out;
        }
        gqp_drop_owner(r);
    }
out:
    IOFreeData(sc,sizeof(*sc));
    return ret;
}
static void gw_qmp_stop(giulia_wifi_runtime *r) {
    if(__atomic_load_n(&gw_qmp.owner,__ATOMIC_ACQUIRE)!=r)return;
    if(!gw_qmp.state.owned && !gw_qmp.state.leased) {gqp_drop_owner(r);return;}
    if(gw_qmp.state.pending || gw_qmp.state.phase!=QPT_READY) {
        r->qmp_retained=1;
        IOLog("GIULIA QMP: retaining uncertain channel and owner phase=%u pending=%u\n",gw_qmp.state.phase,gw_qmp.state.pending);return;
    }
    struct qpt_io io=gqp_io(r);int error=qpt_close(&io,&gw_qmp.state);
    IOLog("GIULIA QMP: close result=%d phase=%u pending=%u\n",error,gw_qmp.state.phase,gw_qmp.state.pending);
    if(!error && !__atomic_load_n(&gw_qmp.lease,__ATOMIC_ACQUIRE))gqp_drop_owner(r);
    else r->qmp_retained=1;
}
/* Serialized dynamic BAR window. Preserve the independent static windows.
 * The endpoint's MHI registers stay in BAR's low fixed aperture. */
static unsigned gc_offset(giulia_wifi_runtime *r,uint32_t offset) {
    uint32_t mapped=0,desired=0,window=0;
    if(!gwmap_window(offset,4,r->pci.bar_bytes,0,&mapped,&desired)){r->mapping_error=1;return 0xffffffffu;}
    if(offset<0x80000)return mapped;
    __atomic_store_n(&r->last_bar_off,offset,__ATOMIC_RELAXED);
    if(r->bar_window_valid) {
        window=r->bar_window_cached;
    } else {
        window=gw_read_region(r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG);
        if(window==0xffffffffu){r->mapping_error=1;return 0xffffffffu;}
        r->bar_window_cached=window;r->bar_window_valid=1;
    }
    if(!gwmap_window(offset,4,r->pci.bar_bytes,window,&mapped,&desired)){r->mapping_error=1;return 0xffffffffu;}
    if(desired!=window) {
        gw_write_region(r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG,desired);
        if(gw_read_region(r,GWMAP_BAR,GWMAP_BAR_WINDOW_REG)!=desired){
            r->bar_window_valid=0;r->mapping_error=1;return 0xffffffffu;
        }
        r->bar_window_cached=desired;
    }
    return mapped;
}
static uint32_t gc_read(void *v,uint32_t offset){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;unsigned o=gc_offset(r,offset);
    return o==0xffffffffu?o:gw_read_region(r,GWMAP_BAR,o);}
static void gc_write(void *v,uint32_t offset,uint32_t n){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;unsigned o=gc_offset(r,offset);if(o!=0xffffffffu)gw_write_region(r,GWMAP_BAR,o,n);}
static int gc_receive(void *v,unsigned pipe,const void *p,size_t n) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    unsigned prev_phase=r->station.phase;
    uint32_t prev_map=r->dp.htt_peer_map_cnt,prev_unmap=r->dp.htt_peer_unmap_cnt;
    unsigned in_assoc=(!r->wmi.scanning && prev_phase>GWT_IDLE && prev_phase<GWT_RUN)?1u:0u;
    unsigned htt_rx=(in_assoc && r->assoc_trace_lines<24u && pipe==1u && r->dp.endpoint &&
        p && n>=12u && (unsigned)((const uint8_t *)p)[0]==r->dp.endpoint)?1u:0u;
    int ret=gww_receive(&r->wmi,&r->wio,pipe,p,n);
    if(in_assoc && r->assoc_trace_lines<24u) {
        if(r->dp.htt_peer_map_cnt!=prev_map) {
            r->assoc_trace_lines++;
            IOLog("GIULIA WIFI ASSOC: htt_map cnt=%u peer=%u ast=0x%x/0x%x msg=0x%x phase=%u\n",
                r->dp.htt_peer_map_cnt,r->dp.peer_id,r->dp.ast_index,r->dp.ast_hash,
                r->dp.last_htt_t2h_msg,r->station.phase);
        } else if(r->dp.htt_peer_unmap_cnt!=prev_unmap) {
            r->assoc_trace_lines++;
            IOLog("GIULIA WIFI ASSOC: htt_unmap cnt=%u peer=%u msg=0x%x phase=%u->%u\n",
                r->dp.htt_peer_unmap_cnt,r->dp.peer_id,r->dp.last_htt_t2h_msg,prev_phase,r->station.phase);
        } else if(htt_rx) {
            r->assoc_trace_lines++;
            IOLog("GIULIA WIFI ASSOC: htt_msg=0x%x len=%u mapped=%u peer=%u phase=%u\n",
                r->dp.last_htt_t2h_msg,(unsigned)n,r->dp.peer_mapped,r->dp.peer_id,r->station.phase);
        }
    }
    return ret;
}
static int gw_send(void *v,unsigned pipe,const void *p,size_t n){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;int e=gwc_send(&r->ce,&r->cio,pipe,p,n);return e==GWC_FULL?2:e?1:0;}
static void gw_post_rx_trace(giulia_wifi_runtime *r,unsigned step) {
    __atomic_store_n(&r->scan_step,step,__ATOMIC_RELAXED);
    if(r->post_rx_step_trace_active && r->post_rx_trace_lines<64u) {
        r->post_rx_trace_lines++;
        IOLog("GIULIA WIFI POST-RX: iter=%u step=%u bar=0x%x\n",
            r->scan_poll_iter,step,__atomic_load_n(&r->last_bar_off,__ATOMIC_RELAXED));
        IOSleep(5);
    }
}
static void gc_trace(void *v,unsigned kind,unsigned a,unsigned b,unsigned c,unsigned d) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(!r || !r->post_rx_trace_active || r->post_rx_trace_lines>=64u)return;
    /* Skip empty ring polls so the 64-line budget survives until real 5 GHz RX. */
    if(kind==GWC_TRACE_READ_HP && b==c)return;
    r->post_rx_trace_lines++;
    const char *name=kind==GWC_TRACE_READ_HP?"read_hp":kind==GWC_TRACE_RX_DESC?"rx_desc":
        kind==GWC_TRACE_CB_ENTER?"cb_enter":kind==GWC_TRACE_CB_DONE?"cb_done":
        kind==GWC_TRACE_WRITE_TP?"write_tp":kind==GWC_TRACE_REFILL?"refill":
        kind==GWC_TRACE_WRITE_HP?"write_hp":"unknown";
    IOLog("GIULIA CE SUB: iter=%u op=%s pipe=%u a=0x%x b=0x%x c=0x%x\n",
        r->scan_poll_iter,name,a,b,c,d);
    IOSleep(5);
}
static void gw_wmi_event_trace(void *v,unsigned event,size_t len) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(!r)return;
    if(r->post_rx_trace_active && r->post_rx_trace_lines<64u) {
        r->post_rx_trace_lines++;
        IOLog("GIULIA WMI: ev_pre=0x%x n=%u\n",event,(unsigned)len);
        IOSleep(5);
    }
    if(!r->wmi.scanning && r->station.phase>GWT_IDLE && r->station.phase<GWT_RUN &&
       r->assoc_trace_lines<24u) {
        if(event==0x7001u) {
            if(r->assoc_trace_7001>=6u)return;
            r->assoc_trace_7001++;
        }
        r->assoc_trace_lines++;
        IOLog("GIULIA WIFI ASSOC: wmi=0x%x len=%u phase=%u tx_pend=%u key_pend=%u\n",
            event,(unsigned)len,r->station.phase,r->station.tx_pending,r->station.key_pending);
    }
}
static void gw_wmi_7001_trace(void *v,unsigned step,unsigned a,unsigned b,unsigned c,unsigned d,int e,unsigned f,const uint8_t *hex,unsigned hex_len) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(!r || !r->post_rx_trace_active)return;
    unsigned diag_mode=(r->wmi.rx_7001_mode!=GWW_7001_NORMAL)?1u:0u;
    unsigned cap=diag_mode?96u:12u;
    if(r->wmi_7001_trace_lines>=cap)return;
    if(!diag_mode && step!=GWW_7001_STEP_HDR)return;
    r->wmi_7001_trace_lines++;
    if(step==GWW_7001_STEP_HDR) {
        IOLog("GIULIA 7001: hdr chan=%u snr=%u len=%u st=0x%x rssi=%d freq=%u\n",a,b,c,d,e,f);
    } else if(step==GWW_7001_STEP_FRAME16) {
        char buf[33];
        static const char hx[]="0123456789abcdef";
        unsigned n=hex && hex_len<=16u?hex_len:0u;
        for(unsigned i=0;i<n;i++){buf[i*2]=hx[(hex[i]>>4)&15u];buf[i*2+1]=hx[hex[i]&15u];}
        buf[n*2]=0;
        IOLog("GIULIA 7001: frame[0..%u]=%s\n",n,buf);
    } else {
        const char *name=step==GWW_7001_STEP_TLV44_OK?"tlv44_ok":
            step==GWW_7001_STEP_TLV17_OK?"tlv17_ok":
            step==GWW_7001_STEP_BCN_IN?"bcn_in":
            step==GWW_7001_STEP_BCN_OUT?"bcn_out":
            step==GWW_7001_STEP_LOG_OUT?"log_out":
            step==GWW_7001_STEP_EVT_IN?"evt_in":
            step==GWW_7001_STEP_EVT_OUT?"evt_out":
            step==GWW_7001_STEP_SKIP_HDR?"skip_hdr":
            step==GWW_7001_STEP_SKIP_CAP?"skip_cap":"unknown";
        IOLog("GIULIA 7001: step=%s a=%u b=%u c=%u d=%u\n",name,a,b,c,d);
    }
    IOSleep(5);
}
static int gw_pump(void *v,unsigned us){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    if(r->mapping_error)return 1;
    gw_post_rx_trace(r,2u);
    int e=gwm_poll(&r->mio,&r->mhi,128);
    if(!e){gw_post_rx_trace(r,3u);e=gwc_poll(&r->ce,&r->cio);}
    int idle_scan_dp_skip=r->wmi.scanning && r->station.phase==GWT_IDLE &&
        !r->dp.authorized && !r->dp.peer_mapped && !r->dp.tx_pending &&
        !r->dp.reo_pending && !r->reclaim_pending;
    if(!e && r->dp.active && !idle_scan_dp_skip){
        gw_post_rx_trace(r,4u);
        e=gwd_poll(&r->dp,&r->dio,64);
    }
    gw_delay(v,us);return e||r->qmi.error||r->wmi.error||r->mapping_error;}
static void gw_notice(void *v,unsigned status,uint32_t id){giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    /* WMI dispatch owns the runtime lock. Defer BSD notification until the
     * worker has retired the RX descriptor and released that lock. */
    r->scan_notice_pending=1;r->scan_notice_status=status;r->scan_notice_id=id;
    __atomic_store_n(&r->scan_dump_pending,1u,__ATOMIC_RELEASE);
    IOLog("GIULIA WIFI: scan id=%u status=%u BSS=%u\n",id,status,r->wmi.bss_count);
}
static int gw_handoff(void) {
    char text[225]={0},pending[225]={0};
    bool normal=PE_parse_boot_argn("giulia_wifi5",text,sizeof(text));
    bool prepared=PE_parse_boot_argn("giulia_wifip",pending,sizeof(pending));
    if(normal && prepared)return 0;
    return prepared?(int)gwl_handoff(pending,1):normal?(int)gwl_handoff(text,0):0;
}
static bool gw_firmware(giulia_wifi_runtime *r) {
    const struct mach_header_64 *h=&_mh_execute_header;
    if(h->magic!=MH_MAGIC_64 || h->ncmds>128 || h->sizeofcmds>0x10000)return false;
    const uint8_t *p=(const uint8_t *)(h+1);size_t left=h->sizeofcmds;struct segment_command_64 firmware;bzero(&firmware,sizeof(firmware));bool found=false;
    for(unsigned i=0;i<h->ncmds;i++) {
        if(left<sizeof(struct load_command))return false;struct load_command command;memcpy(&command,p,sizeof(command));
        if(command.cmdsize<8 || command.cmdsize>left || (command.cmdsize&7))return false;
        if(command.cmd==LC_SEGMENT_64 && command.cmdsize>=sizeof(struct segment_command_64)) {
            struct segment_command_64 seg;memcpy(&seg,p,sizeof(seg));
            if(!strncmp(seg.segname,"__WIFI_FW",16)){
                if(found || command.cmdsize!=sizeof(seg) || seg.nsects || seg.flags || seg.initprot!=VM_PROT_READ || seg.maxprot!=VM_PROT_READ)return false;
                firmware=seg;found=true;
            }
        }
        p+=command.cmdsize;left-=command.cmdsize;
    }
    if(left || !found || firmware.filesize!=GW_FIRMWARE_PACK_BYTES || firmware.vmaddr<gVirtBase ||
        firmware.vmsize<firmware.filesize || firmware.vmaddr-gVirtBase>gPhysSize ||
        firmware.vmsize>gPhysSize-(firmware.vmaddr-gVirtBase))return false;
    uint64_t delta=firmware.vmaddr-gVirtBase;
    if(delta>UINT64_MAX-gPhysBase || firmware.filesize>UINT64_MAX-(gPhysBase+delta))return false;
    uint64_t physical=gPhysBase+delta;
    /* arm_vm_prot_init only maps its known segment names. The loader reserves
     * __WIFI_FW through TopOfKernelData, but it must not be dereferenced via
     * an assumed static virtual mapping. Map that bounded physical RAM here. */
    r->firmware_memory=IOMemoryDescriptor::withPhysicalAddress(physical,firmware.filesize,kIODirectionIn);
    if(!r->firmware_memory)return false;
    r->firmware_map=r->firmware_memory->map(kIOMapReadOnly|kIOMapCopybackCache);
    if(!r->firmware_map || !r->firmware_map->getVirtualAddress() || r->firmware_map->getLength()<firmware.filesize)return false;
    const void *data=(const void *)r->firmware_map->getVirtualAddress();
    if(!gwf_open(&r->firmware,data,firmware.filesize,gw_firmware_pack_sha256))return false;
    IOLog("GIULIA WIFI: firmware pack mapped read-only and digest verified\n");return true;
}
static bool gw_allocate(giulia_wifi_runtime *r) {
    /* Physical addresses below feed our own SMMU, never an implicit mapper. */
    const IOOptionBits options=kIODirectionInOut|kIOMemoryHostPhysicallyContiguous|kIOMemoryMapperNone|kIOMapInhibitCache;
    r->arena=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,options,GW_ARENA_BYTES,0x200000);
    r->tables=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,options,0x4000,0x4000);
    if(!r->arena || !r->tables)return false;
    IOByteCount bytes=0;r->arena_pa=r->arena->getPhysicalSegment(0,&bytes,kIOMemoryMapperNone);
    if(bytes<GW_ARENA_BYTES || (r->arena_pa&0x1fffff))return false;
    r->table_pa=r->tables->getPhysicalSegment(0,&bytes,kIOMemoryMapperNone);
    if(bytes<0x4000 || (r->table_pa&0x3fff))return false;
    if(r->arena_pa<gPhysBase || gPhysSize<GW_ARENA_BYTES || r->arena_pa-gPhysBase>gPhysSize-GW_ARENA_BYTES ||
        r->table_pa<gPhysBase || r->table_pa-gPhysBase>gPhysSize-0x4000)return false;
    r->memory=(uint8_t *)r->arena->getBytesNoCopy();
    return gwmap_dma_init(&r->dma,(uintptr_t)r->memory,r->arena_pa,GW_IOVA,GW_ARENA_BYTES) &&
        gwmap_dma_tables_valid(&r->dma,(uintptr_t)r->tables->getBytesNoCopy(),r->table_pa,0x4000);
}
#include "giulia_wifi_network_impl.h"
static __attribute__((noinline)) int gw_bringup(giulia_wifi_runtime *r) {
    r->error_domain="XNU_PCIE";r->operation="link-training";
    if(r->handoff_mode==2) {r->stage=9;int e=gw_xnu_link(r);if(e)return e;}
    r->error_domain="WIFI_SETUP";r->operation="firmware-map";
    r->stage=1;if(!gw_firmware(r))return 1;
    r->operation="controller-mmio-map";
    r->root=gw_map_region(r,GWMAP_ROOT);
    r->config=gw_map_region(r,GWMAP_CFG);
    r->parf=gw_map_region(r,GWMAP_PARF);
    r->smmu=gw_map_region(r,GWMAP_SMMU);
    if(!r->root || !r->config || !r->parf || !r->smmu)return 2;
    r->pio=(struct gwp_io){r,gp_read,gp_write,gw_delay};r->sio=(struct gws_io){r,gs_read,gs_write,gw_delay,gs_idle,gs_owned,gs_clean};
    r->stage=2;
    r->operation="link-status-recheck";
    if(!(gw_read_region(r,GWMAP_ROOT,0x80)&(1u<<29)) || !(gw_read_region(r,GWMAP_ROOT,0xf28)&(1u<<10)))return 3;
    r->error_domain="PCI_ENUM";r->operation="pci-enumerate";
    int e=gwp_enumerate(&r->pio,&r->pci,0x60300000,0x3d00000);
    IOLog("GIULIA PCI: enumerate result=%d name=%s cap_reason=%s cap_offset=0x%x cap_value=0x%x cap_count=%u pcie=0x%x msi=0x%x msi_control=0x%x bar=0x%llx bytes=0x%llx ready=%u restore_failed=%u\n",
        e,gwp_error_name((unsigned)e),r->pci.cap_reason?r->pci.cap_reason:"not-reached",
        r->pci.cap_offset,r->pci.cap_value,r->pci.cap_count,r->pci.pcie_cap,r->pci.msi_cap,r->pci.msi_control,
        (unsigned long long)r->pci.bar_base,(unsigned long long)r->pci.bar_bytes,r->pci.ready,r->pci.restore_failed);
    if(e)return e;
    r->operation="bar-minimum-size";
    if(r->pci.bar_bytes<0x100000)return GWP_BAD_BAR;
    r->error_domain="WIFI_SETUP";r->operation="bar-mmio-map";
    r->bar=gw_map_region(r,GWMAP_BAR);if(!r->bar)return 4;
    IOLog("GIULIA PCI: BAR mapped pa=0x%llx bytes=0x%llx; endpoint DMA remains disabled\n",
        (unsigned long long)r->pci.bar_base,(unsigned long long)r->pci.bar_bytes);
    /* Reserve contiguous RAM before userspace fragments it while a debugger
     * connects. SID/SMMU publication and device DMA still wait for wifi.start. */
    r->operation="dma-arena-allocation";
    r->stage=3;if(!gw_allocate(r))return 5;
    IOLog("GIULIA WIFI: DMA allocations arena_pa=0x%llx tables_pa=0x%llx bytes=0x%x\n",
        (unsigned long long)r->arena_pa,(unsigned long long)r->table_pa,(unsigned)GW_ARENA_BYTES);
    int wait=0;PE_parse_boot_argn("giulia_wifi_wait",&wait,sizeof(wait));
    if(wait==1) {
        r->operation="await-terminal-start";r->debug_wait=1;
        __atomic_store_n(&gw_terminal_waiting,1u,__ATOMIC_RELEASE);
        IOLog("GIULIA WIFI: awaiting wifi.start before DMA setup\n");
        while(!__atomic_load_n(&gw_terminal_go,__ATOMIC_ACQUIRE) &&
              !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE))IOSleep(25);
        __atomic_store_n(&gw_terminal_waiting,0u,__ATOMIC_RELEASE);
        if(__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE))return 10;
        IOLog("GIULIA WIFI: terminal released DMA setup\n");
    }
    r->operation="requester-sid-claim";
    if(!gwp_sid_claim(&r->pio,&r->sid))return 6;
    r->error_domain="SMMU";r->operation="smmu-take";
    e=gws_take(&r->sio,&r->translation,(uint64_t *)r->tables->getBytesNoCopy(),r->table_pa,r->arena_pa,GW_IOVA,GW_ARENA_BYTES);
    IOLog("GIULIA SMMU: result=%d cb=%u slot=%u active=%u quarantined=%u failed_reg=0x%x actual=0x%x expected=0x%x\n",
        e,r->translation.cb,r->translation.slot,r->translation.active,r->translation.quarantined,
        r->translation.check_offset,r->translation.check_value,r->translation.check_expected);
    if(e)return e;
    r->error_domain="WIFI_SETUP";r->operation="msi-sink";
    if(!gwp_msi_sink(&r->pio,&r->pci,&r->msi,GW_IOVA,GW_ARENA_BYTES,GW_IOVA+GWM_MSI_SINK))return 7;
    r->mio=(struct gwm_io){r,gm_read,gm_write,gw_delay,gm_ready,gm_master,gm_verify,gm_sync,gm_receive,r->memory,GW_IOVA,GW_ARENA_BYTES,GWMAP_BAR_DIRECT_BYTES,gm_state_log};
    r->qio=(struct gwq_io){r,gq_send,gq_pump,gq_allocate,gq_clean,gq_asset,GW_IOVA+GW_ALLOC_START,GW_ARENA_BYTES-GW_ALLOC_START,gw_now,gq_power};
    r->cio=(struct gwc_io){r,gc_read,gc_write,gm_ready,gc_sync,gc_receive,r->memory+GW_CE_OFFSET,GW_IOVA+GW_CE_OFFSET,gc_trace};
    r->wio=(struct gww_io){r,gw_send,gw_pump,gw_now,gw_notice};
    r->wmi.mem_context=r;r->wmi.mem_alloc=gq_allocate;r->wmi.mem_clean=gq_clean;
    r->wmi.event_trace_context=r;r->wmi.event_trace=gw_wmi_event_trace;
    r->wmi.event_7001_trace_context=r;r->wmi.event_7001_trace=gw_wmi_7001_trace;
    r->stage=4;r->error_domain="MHI";r->operation="mhi-probe";
    e=gwm_probe(&r->mio,&r->mhi);
    IOLog("GIULIA MHI: probe result=%d soc=0x%x major=%u bhi=0x%x bhie=0x%x ee=%u\n",
        e,r->mhi.soc,r->mhi.major,r->mhi.bhi,r->mhi.bhie,r->mhi.ee);
    if(e)return e;
    r->error_domain="WIFI_SETUP";r->operation="firmware-select";
    struct gwf_asset firmware;if(!gwf_main(&r->firmware,r->mhi.major,&firmware))return 8;
    r->error_domain="MHI";r->operation="mhi-boot";
    e=gwm_boot(&r->mio,&r->mhi,firmware.data,firmware.bytes,(uint32_t)mach_absolute_time());
    IOLog("GIULIA MHI: boot result=%d stage=%u bhi_status=0x%x bhie_status=0x%x ee=%u bus_master=%u quarantined=%u\n",
        e,r->mhi.stage,r->mhi.bhi_status,r->mhi.bhie_status,r->mhi.ee,r->mhi.bus_master,r->mhi.quarantined);
    if(e)return e;
    r->operation="mhi-start-channels";
    IOLog("GIULIA MHI: firmware mission entered_ms=%llu\n",(unsigned long long)gw_now(NULL));
    e=gwm_start_channels(&r->mio,&r->mhi);if(e)return e;
    r->error_domain="QMI";r->operation="qmi-initialize";
    uint64_t qmi_started=gw_now(NULL);
    IOLog("GIULIA QMI: host features=0x%llx qdss_configuration_supplied=0\n",
        (unsigned long long)GWQ_HOST_FEATURE_QDSS_CFG_MISS);
    r->stage=5;e=gwq_initialize(&r->qmi,&r->qio,r->mhi.major);
    IOLog("GIULIA QMI: initialize result=%d last_message=0x%x remote_error=%u node=0x%x port=0x%x memory_ready=%u provisioned=%u fw_ready=%u\n",
        e,r->qmi.last_message,r->qmi.remote_error,r->qmi.node,r->qmi.port,
        r->qmi.mem_ready,r->qmi.provisioned,r->qmi.fw_ready);
    IOLog("GIULIA QMI: identity cap_bytes=%u chip_present=%u chip_bytes=%u chip=0x%x family=0x%x board_present=%u board_bytes=%u board=0x%x board_default=%u soc=0x%x firmware=0x%x\n",
        r->qmi.cap_response_bytes,r->qmi.chip_info_present,r->qmi.chip_info_bytes,r->qmi.chip,r->qmi.chip_family,
        r->qmi.board_info_present,r->qmi.board_info_bytes,r->qmi.board,r->qmi.board_default,
        r->qmi.soc,r->qmi.firmware);
    IOLog("GIULIA QMI: PMU present=%u bytes=%u count=%u valid=%u bad_entry=%u\n",
        r->qmi.pmu_present,r->qmi.pmu_bytes,r->qmi.pmu_count,r->qmi.pmu_valid,r->qmi.pmu_bad_entry);
    if(r->qmi.pmu_valid)for(unsigned i=0;i<r->qmi.pmu_count && i<16;i++)
        IOLog("GIULIA QMI: PMU index=%u pin=%s wake_valid=%u wake_mv=%u sleep_valid=%u sleep_mv=%u\n",
            i,r->qmi.pmu[i].pin_name,r->qmi.pmu[i].wake_valid,r->qmi.pmu[i].wake_mv,
            r->qmi.pmu[i].sleep_valid,r->qmi.pmu[i].sleep_mv);
    IOLog("GIULIA QMI: indications count=%u last=0x%x unknown=%u last_unknown=0x%x mask=0x%llx elapsed_ms=%llu mhi_status=0x%x ee=0x%x\n",
        r->qmi.indication_count,r->qmi.last_indication,r->qmi.unknown_indications,r->qmi.last_unknown_indication,
        (unsigned long long)r->qmi.indication_mask,(unsigned long long)(gw_now(NULL)-qmi_started),
        gw_read_region(r,GWMAP_BAR,0x48),gw_read_region(r,GWMAP_BAR,r->mhi.bhi+0x28));
    IOLog("GIULIA QMI: timing timeout_phase=%u start_ms=%llu elapsed_ms=%llu host_cap_ms=%llu memory_ready_ms=%llu cap_ms=%llu m3_ms=%llu fw_ready_ms=%llu rpc_elapsed_ms=%llu\n",
        r->qmi.timeout_phase,(unsigned long long)r->qmi.mission_started_ms,(unsigned long long)r->qmi.elapsed_ms,
        (unsigned long long)r->qmi.host_cap_ms,(unsigned long long)r->qmi.memory_ready_ms,(unsigned long long)r->qmi.cap_ms,
        (unsigned long long)r->qmi.m3_ms,(unsigned long long)r->qmi.fw_ready_ms,(unsigned long long)r->qmi.rpc_elapsed_ms);
    IOLog("GIULIA QMI: platform configured=%u result=%d completed_ms=%llu filtered=%u last_src=0x%x:0x%x last_dst=0x%x:0x%x\n",
        r->qmi.pmu_configured,r->qmi.platform_error,(unsigned long long)r->qmi.pmu_config_ms,
        r->qmi.filtered_data_packets,r->qmi.filtered_src_node,r->qmi.filtered_src_port,r->qmi.filtered_dst_node,r->qmi.filtered_dst_port);
    gw_dma_snapshot(r,"after-qmi-initialize");
    if(e)return e;
    IOLog("GIULIA QMI: requested_memory count=%u bytes=%llu failed_index=%u failed_type=%u\n",
        r->qmi.mem_request_count,(unsigned long long)r->qmi.mem_requested_bytes,
        r->qmi.mem_failure_index,r->qmi.mem_failure_type);
    r->error_domain="CE";r->operation="ce-initialize";
    r->stage=6;e=gwc_init(&r->ce,&r->cio);if(e)return e;
    uint8_t pipes[180],services[168];gwc_qmi_tables(pipes,services);
    r->error_domain="QMI";r->operation="qmi-configure";
    e=gwq_configure(&r->qmi,&r->qio,pipes,9,services,14);if(e)return e;
    r->error_domain="DATA";r->operation="datapath-prepare";
    e=gn_prepare(r);if(e)return e;
    r->error_domain="WMI";r->operation="wmi-initialize";
    r->stage=7;e=gww_initialize(&r->wmi,&r->wio,r->mac);
    if(e){IOLog("GIULIA WMI: fail err=%u htc=%u ep=%u ct=%u alloc=%u c=%u cs=%u me=%u mm=%u sr=%u ext=%u ext2=%u fr=%u le=0x%x ce=%u mr=%u ma=%u mb=%llu mode=%u pmv=%u phy=%u bss=%u abi=0x%x:0x%x f1=0x%x f2=0x%x\n",
        (unsigned)e,r->wmi.htc_ready,r->wmi.endpoint,r->wmi.credit_total,r->wmi.credit_alloc,r->wmi.credits,
        r->wmi.credit_size,r->wmi.max_endpoints,r->wmi.max_message,r->wmi.service_ready,r->wmi.service_ext,
        r->wmi.service_ext2,r->wmi.fw_ready,r->wmi.last_event,r->ce.error,r->wmi.mem_req_count,r->wmi.mem_alloc_count,
        (unsigned long long)r->wmi.mem_total_bytes,r->wmi.hw_mode,r->wmi.peer_metadata_ver,
        r->wmi.num_phy,r->wmi.max_bssid_indicator,
        r->wmi.fw_abi[0],r->wmi.fw_abi[1],r->wmi.init_flag1,r->wmi.init_flags2);return e;}
    IOLog("GIULIA WMI: ready ep=%u ct=%u alloc=%u c=%u cs=%u me=%u mm=%u chains=%u bands=0x%x tx=0x%x rx=0x%x mr=%u ma=%u mb=%llu mode=%u pmv=%u\n",
        r->wmi.endpoint,r->wmi.credit_total,r->wmi.credit_alloc,r->wmi.credits,r->wmi.credit_size,
        r->wmi.max_endpoints,r->wmi.max_message,r->wmi.chains,r->wmi.bands,r->wmi.tx_chain_mask,r->wmi.rx_chain_mask,
        r->wmi.mem_req_count,r->wmi.mem_alloc_count,(unsigned long long)r->wmi.mem_total_bytes,
        r->wmi.hw_mode,r->wmi.peer_metadata_ver);
    r->operation="regulatory-country";
    e=gww_set_country_cn(&r->wmi,&r->wio);
    if(e){IOLog("GIULIA WMI: reg fail err=%u valid=%u reg_err=%u gen=%u count=%u le=0x%x reason=%u fix=%u arr=%u st=%u nphy=%u n2=%u n5=%u cc=%02x%02x t0=%u:%u bad=%u:0x%x\n",
        (unsigned)e,r->wmi.regulatory.valid,r->wmi.regulatory.error,r->wmi.regulatory.generation,
        r->wmi.regulatory.count,r->wmi.last_event,
        r->wmi.regulatory.last_reason,r->wmi.regulatory.last_fixed,r->wmi.regulatory.last_array,
        r->wmi.regulatory.last_status,r->wmi.regulatory.last_num_phy,r->wmi.regulatory.last_n2,r->wmi.regulatory.last_n5,
        (unsigned)r->wmi.regulatory.last_cc[0],(unsigned)r->wmi.regulatory.last_cc[1],
        r->wmi.regulatory.last_tag0,r->wmi.regulatory.last_len0,
        r->wmi.regulatory.last_bad_idx,r->wmi.regulatory.last_bad_val);return e;}
    IOLog("GIULIA WMI: reg ok cc=%c%c gen=%u count=%u n2=%u n5=%u bw2=%u:%u bw5=%u:%u t0=%u:%u\n",
        r->wmi.regulatory.country[0],r->wmi.regulatory.country[1],r->wmi.regulatory.generation,
        r->wmi.regulatory.count,r->wmi.regulatory.last_n2,r->wmi.regulatory.last_n5,
        r->wmi.regulatory.min_bw[0],r->wmi.regulatory.max_bw[0],
        r->wmi.regulatory.min_bw[1],r->wmi.regulatory.max_bw[1],
        r->wmi.regulatory.last_tag0,r->wmi.regulatory.last_len0);
    IOLog("GIULIA WMI: chan_list ok count=%u active=%u gen=%u\n",
        r->wmi.chan_list_count,r->wmi.chan_list_active,r->wmi.chan_list_generation);
    r->error_domain="DATA";r->operation="datapath-start";
    e=gn_start(r);
    if(e){IOLog("GIULIA DP: start fail err=%u stage=%u ep=%u ver=0x%x\n",
        (unsigned)e,r->dp.stage,r->dp.endpoint,r->dp.version);return e;}
    r->stage=8;return 0;
}
static void gw_shutdown(giulia_wifi_runtime *r) {
    r->ready=0;r->powered=0;r->scan_pending=0;
    gn_disable(r);
    /* DMA uses copies in the owned arena, never this original pack mapping. */
    r->firmware.valid=0;OSSafeReleaseNULL(r->firmware_map);OSSafeReleaseNULL(r->firmware_memory);
    unsigned mhi_was_active=r->mhi.bus_master;
    unsigned mhi_already_reset=r->mhi.error && !r->mhi.bus_master;
    unsigned dp_rings_stopped=0;
    if(mhi_already_reset) {
        /* gwm_fail() already asserted MHICTRL.RESET and cleared BME=0; do not
         * touch CE or UMAC BAR-windowed registers while WCN7850 is in reset. */
        if(r->ce.active || r->dp.prepared || r->dp.saved_count)r->quarantine=1;
    } else {
        if(r->ce.active && !gwc_stop(&r->ce,&r->cio))r->quarantine=1;
        if(mhi_was_active && (r->dp.prepared || r->dp.saved_count)) {
            if(gwd_stop_rings(&r->dp,&r->dio))dp_rings_stopped=1;
            else r->quarantine=1;
        }
    }
    if(r->mhi.bus_master && !gwm_stop(&r->mio,&r->mhi))r->quarantine=1;
    if(r->pci.ready && !gwp_master(&r->pio,&r->pci,0,0))r->quarantine=1;
    if(r->quarantine || r->mhi.quarantined || r->translation.quarantined){
        r->bar_window_valid=0;r->bar_window_cached=0;return; /* Never free/retarget outstanding DMA. */
    }
    if(r->dp.prepared || r->dp.saved_count) {
        if(mhi_was_active && dp_rings_stopped)gwd_mark_reset(&r->dp);
        else if(!gwd_stop(&r->dp,&r->dio)){r->bar_window_valid=0;r->bar_window_cached=0;r->quarantine=1;return;}
    }
    r->bar_window_valid=0;r->bar_window_cached=0;
    if(r->station.wmi)gwt_quiesced(&r->station);
    gw_qmp_stop(r);
    if(r->msi.changed&&!gwp_msi_restore(&r->pio,&r->msi))r->quarantine=1;
    if(r->translation.changed&&gws_restore(&r->sio,&r->translation))r->quarantine=1;
    if(r->sid.changed&&!gwp_sid_restore(&r->pio,&r->sid))r->quarantine=1;
    if(r->pci.changed&&!gwp_restore(&r->pio,&r->pci))r->quarantine=1;
    if(!r->quarantine){OSSafeReleaseNULL(r->arena);OSSafeReleaseNULL(r->tables);r->memory=NULL;
        bzero(&r->dma,sizeof(r->dma));gw_unmap_regions(r);}
}
static void gw_unpublish(giulia_wifi_runtime *r) {
    if(r->service){r->service->terminate();r->service->detach(r->owner);OSSafeReleaseNULL(r->service);}
    /* ifnet_detach is asynchronous. gn_detached owns the matching release. */
    if(r->interface)(void)ifnet_detach(r->interface);
}
static void gw_worker(void *v,wait_result_t) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)v;
    __atomic_store_n(&gw_active_runtime,r,__ATOMIC_RELEASE);
    r->error=(unsigned)gw_bringup(r);
    if(!r->error && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)){
        r->error_domain="WIFI_SETUP";r->operation="publish-interface";
        IOLockLock(r->lock);r->ready=1;r->powered=1;IOLockUnlock(r->lock);
        if(!r->owner->publishInterface())r->error=9;}
    if(!r->error && r->service)IOLog("GIULIA WIFI: PCIe/MHI/QMI/WMI ready; en0 station service published; not yet associated\n");
    while(!r->error && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)) {
        r->error_domain="TRANSPORT";r->operation="transport-poll";
        if(!r->post_en0_stage){r->post_en0_stage=1;IOLog("GIULIA WIFI: post-en0 loop enter\n");}
        unsigned ev_snap_start=0,ev_snap_n=0,mgmt_snap_start=0,mgmt_snap_n=0;
        unsigned log_first_drop=0,do_hb=0;
        struct gww_scan_ev_log ev_snap[GWW_SCAN_EV_LOG_MAX];
        struct gww_mgmt_rx_log mgmt_snap[GWW_MGMT_RX_LOG_MAX];
        unsigned dr_rsn=0,dr_cnt=0,dr_ev=0,dr_len=0,dr_tag=0,dr_tlen=0;
        uint64_t hb_t=0;
        unsigned hb_iter=0,hb_ev=0,hb_mgmt=0,hb_bcn=0,hb_bss=0,hb_drop=0,hb_st=0,hb_ee=0,hb_err=0,hb_step=0;
        uint32_t hb_mhi=0,hb_bar=0;
        IOLockLock(r->lock);
        r->scan_poll_iter++;
        if(r->station.phase==GWT_IDLE){r->assoc_trace_lines=0;r->assoc_trace_7001=0;}
        if(r->post_rx_trace_id!=r->wmi.scan_id) {
            r->post_rx_trace_id=r->wmi.scan_id;
            r->post_rx_trace_lines=0;r->post_rx_trace_iters=0;
            r->wmi_7001_trace_lines=0;
            r->post_rx_trace_is_5g=gww_scan_has_5g(&r->wmi.scan_request);
            r->post_rx_trace_active=0;r->post_rx_step_trace_active=0;
        }
        unsigned step_trace=(r->wmi.scanning && r->wmi.mgmt_rx_events>0 &&
                             r->post_rx_trace_iters<2u && r->post_rx_trace_lines<64u)?1u:0u;
        unsigned tracing_iter=(r->wmi.scanning && r->post_rx_trace_lines<64u &&
                               (r->post_rx_trace_is_5g || step_trace))?1u:0u;
        r->post_rx_step_trace_active=step_trace;
        r->post_rx_trace_active=tracing_iter;
        gw_post_rx_trace(r,1u);
        gn_work(r);
        if(r->post_en0_stage==1){r->post_en0_stage=2;IOLog("GIULIA WIFI: post-en0 gn_work ok\n");}
        r->error=(unsigned)gw_pump(r,0);
        gw_post_rx_trace(r,5u);
        gww_tick(&r->wmi,&r->wio);
        if(r->post_en0_stage==2){r->post_en0_stage=3;IOLog("GIULIA WIFI: post-en0 pump ok err=%u\n",r->error);}
        if(r->scan_ev_logged_id!=r->wmi.scan_id) {
            r->scan_ev_logged_id=r->wmi.scan_id;r->scan_ev_logged_count=0;
        }
        if(r->wmi.scan_ev_log_count>r->scan_ev_logged_count) {
            unsigned max_ev=r->wmi.scan_ev_log_count<GWW_SCAN_EV_LOG_MAX?r->wmi.scan_ev_log_count:GWW_SCAN_EV_LOG_MAX;
            if(max_ev>r->scan_ev_logged_count) {
                ev_snap_start=r->scan_ev_logged_count;
                ev_snap_n=max_ev-r->scan_ev_logged_count;
                for(unsigned i=0;i<ev_snap_n;i++)ev_snap[i]=r->wmi.scan_ev_log[ev_snap_start+i];
                r->scan_ev_logged_count=max_ev;
            }
        }
        if(r->mgmt_rx_logged_id!=r->wmi.scan_id) {
            r->mgmt_rx_logged_id=r->wmi.scan_id;r->mgmt_rx_logged_count=0;
        }
        if(r->wmi.mgmt_rx_log_count>r->mgmt_rx_logged_count) {
            unsigned max_m=r->wmi.mgmt_rx_log_count<GWW_MGMT_RX_LOG_MAX?r->wmi.mgmt_rx_log_count:GWW_MGMT_RX_LOG_MAX;
            if(max_m>r->mgmt_rx_logged_count) {
                mgmt_snap_start=r->mgmt_rx_logged_count;
                mgmt_snap_n=max_m-r->mgmt_rx_logged_count;
                for(unsigned i=0;i<mgmt_snap_n;i++)mgmt_snap[i]=r->wmi.mgmt_rx_log[mgmt_snap_start+i];
                r->mgmt_rx_logged_count=max_m;
            }
        }
        if(r->wmi.mgmt_rx_drops && r->mgmt_rx_drop_logged!=r->wmi.scan_id) {
            r->mgmt_rx_drop_logged=r->wmi.scan_id;log_first_drop=1;
            dr_rsn=r->wmi.mgmt_rx_drop_reason;dr_cnt=r->wmi.mgmt_rx_drops;
            dr_ev=r->wmi.fail_event;dr_len=r->wmi.fail_len;dr_tag=r->wmi.fail_tag;dr_tlen=r->wmi.fail_tlv_len;
        }
        if(r->wmi.scanning) {
            uint64_t now_ms=gw_now(NULL);
            if(!r->scan_hb_next_ms){r->scan_hb_lines=0;r->scan_hb_next_ms=now_ms;}
            if(r->scan_hb_lines<30u && now_ms>=r->scan_hb_next_ms) {
                r->scan_hb_lines++;
                r->scan_hb_next_ms=now_ms+(r->scan_hb_lines==1u?250u:1000u);
                do_hb=1;
                hb_t=now_ms;hb_iter=r->scan_poll_iter;
                hb_ev=r->wmi.scan_events;hb_mgmt=r->wmi.mgmt_rx_events;
                hb_bcn=r->wmi.mgmt_rx_beacons;hb_bss=r->wmi.bss_count;
                hb_drop=r->wmi.mgmt_rx_drops;hb_st=r->wmi.last_scan_event;
                hb_mhi=r->mhi.mhi_status;hb_ee=r->mhi.ee;hb_err=r->error;
                hb_step=__atomic_load_n(&r->scan_step,__ATOMIC_RELAXED);
                hb_bar=__atomic_load_n(&r->last_bar_off,__ATOMIC_RELAXED);
            }
        } else {
            r->scan_hb_next_ms=0;r->scan_hb_lines=0;
        }
        IOLockUnlock(r->lock);
        for(unsigned i=0;i<ev_snap_n;i++)
            IOLog("GIULIA WMI: scan_ev[%u] kind=0x%x reason=%u freq=%u req=0x%x id=0x%x vdev=%u\n",
                ev_snap_start+i,ev_snap[i].event,ev_snap[i].reason,ev_snap[i].freq,
                ev_snap[i].req_id,ev_snap[i].scan_id,ev_snap[i].vdev_id);
        for(unsigned i=0;i<mgmt_snap_n;i++)
            IOLog("GIULIA WMI: mgmt_rx[%u] len=%u status=0x%x freq=%u chan=%u snr=%u rssi=%d fc=0x%x bss=%u\n",
                mgmt_snap_start+i,mgmt_snap[i].len,mgmt_snap[i].status,mgmt_snap[i].freq,
                mgmt_snap[i].chan,mgmt_snap[i].snr,mgmt_snap[i].rssi,mgmt_snap[i].fc,mgmt_snap[i].bss);
        if(log_first_drop)
            IOLog("GIULIA WMI: first mgmt_drop reason=%u drops=%u ev=0x%x len=%u tag=%u tlen=%u\n",
                dr_rsn,dr_cnt,dr_ev,dr_len,dr_tag,dr_tlen);
        if(do_hb)
            IOLog("GIULIA WIFI SCAN HB: t=%llu iter=%u ev=%u mgmt=%u bcn=%u bss=%u drop=%u st=%u mhi=0x%x ee=%u err=%u step=%u bar=0x%x\n",
                (unsigned long long)hb_t,hb_iter,hb_ev,hb_mgmt,hb_bcn,hb_bss,hb_drop,hb_st,
                hb_mhi,hb_ee,hb_err,hb_step,hb_bar);
        gw_post_rx_trace(r,6u);
        if(step_trace)r->post_rx_trace_iters++;
        r->post_rx_step_trace_active=0;
        r->post_rx_trace_active=0;
        gn_deliver(r);
        if(__atomic_exchange_n(&r->scan_dump_pending,0u,__ATOMIC_ACQ_REL))gw_log_bss_snapshot(r,"scan-done");
        if(r->post_en0_stage==3){r->post_en0_stage=4;IOLog("GIULIA WIFI: post-en0 deliver ok\n");}
        __atomic_store_n(&r->scan_step,7u,__ATOMIC_RELAXED);
        IOSleep(5);
    }
    if(r->error)IOLog("GIULIA WIFI: failure stage=%u error_domain=%s error_code=%u operation=%s pci_ready=%u mapping_error=%u bar=0x%llx bytes=0x%llx\n",
        r->stage,r->error_domain,r->error,r->operation,r->pci.ready,r->mapping_error,
        (unsigned long long)r->pci.bar_base,(unsigned long long)r->pci.bar_bytes);
    if(r->wmi.error || r->wmi.fail_reason)
        IOLog("GIULIA WMI: fail err=%u le=0x%x fail_ev=0x%x fail_code=%u fail_len=%u fail_tag=%u fail_tlen=%u fail_r=%u mgmt=%u bcn=%u drop=%u(r=%u)\n",
            r->wmi.error,r->wmi.last_event,r->wmi.fail_event,r->wmi.fail_code,r->wmi.fail_len,
            r->wmi.fail_tag,r->wmi.fail_tlv_len,r->wmi.fail_reason,
            r->wmi.mgmt_rx_events,r->wmi.mgmt_rx_beacons,r->wmi.mgmt_rx_drops,r->wmi.mgmt_rx_drop_reason);
    if(r->ce.error)
        IOLog("GIULIA CE: fail err=%u pipe=%u flags=0x%x len=%u head=%u tail=%u\n",
            r->ce.error,r->ce.fail_pipe,r->ce.fail_flags,r->ce.fail_len,r->ce.fail_head,r->ce.fail_tail);
    if(r->dp.error)
        IOLog("GIULIA DP: fail err=%u stage=%u reg=0x%x val=0x%x\n",
            r->dp.error,r->dp.fail_stage,r->dp.fail_reg,r->dp.fail_val);
    if(r->mhi.error)IOLog("GIULIA MHI: diag status=0x%x ee=0x%x errcode=0x%x dbg=0x%x,0x%x,0x%x reg=0x%x val=0x%x rddm=0x%x sfr=%s\n",
        r->mhi.mhi_status,r->mhi.bhi_ee,r->mhi.bhi_errcode,
        r->mhi.bhi_errdbg[0],r->mhi.bhi_errdbg[1],r->mhi.bhi_errdbg[2],
        r->mhi.last_register,r->mhi.last_value,
        r->mhi.rddm_status,r->mhi.rddm_sfr[0]?r->mhi.rddm_sfr:"none");
    if(r->mhi.error && (r->mhi.rddm_status>>30)==2)
        IOLog("GIULIA MHI: rddm tbl=%u mode=%u sram=0x%x:0x%x@0x%x(v=%u) sfr_sz=0x%x bt_n=%u bt=0x%x,0x%x,0x%x,0x%x,0x%x,0x%x frame=0x%x,0x%x,0x%x,0x%x err=0x%x,0x%x,0x%x,0x%x\n",
            r->mhi.rddm_elf_phnum,r->mhi.rddm_bt_mode,
            r->mhi.rddm_sram_base,r->mhi.rddm_sram_size,r->mhi.rddm_sram_off,r->mhi.rddm_sram_verified,
            r->mhi.rddm_sfr_size,r->mhi.rddm_bt_count,
            r->mhi.rddm_bt[0],r->mhi.rddm_bt[1],r->mhi.rddm_bt[2],
            r->mhi.rddm_bt[3],r->mhi.rddm_bt[4],r->mhi.rddm_bt[5],
            r->mhi.rddm_frame[0],r->mhi.rddm_frame[1],r->mhi.rddm_frame[2],r->mhi.rddm_frame[3],
            r->mhi.rddm_err[0],r->mhi.rddm_err[1],r->mhi.rddm_err[2],r->mhi.rddm_err[3]);
    if(r->error)IOSleep(50); /* Flush failure diagnostics over USB CDC before teardown. */
    IOLockLock(r->lock);gw_shutdown(r);IOLockUnlock(r->lock);
    gn_deliver(r);
    gw_unpublish(r);
    if(r->stage==9)
        IOLog("GIULIA WIFI: stopped stage=9 error_domain=XNU_PCIE error_code=%u error_name=%s quarantine=%u\n",
            r->error,gwl_error_name(r->error),r->quarantine);
    else IOLog("GIULIA WIFI: stopped stage=%u error=%u MHI=%u QMI=%u CE=%u WMI=%u quarantine=%u\n",
        r->stage,r->error,r->mhi.error,r->qmi.error,r->ce.error,r->wmi.error,r->quarantine);
    r->owner->setProperty("GiuliaWiFiError",r->error,32);r->owner->setProperty("GiuliaWiFiStage",r->stage,32);
    r->owner->setProperty("GiuliaWiFiMappingError",r->mapping_error,32);
    IO80211Controller *owner=r->owner;
    gw_terminal_detach(r);
    __atomic_store_n(&r->worker_running,0u,__ATOMIC_RELEASE);
    owner->release();thread_terminate(current_thread());
}
bool IO80211Controller::start(IOService *provider) {
    r=NULL;if(!IONetworkController::start(provider))return false;
#if GIULIA_PLATFORM_BROKER_ENABLED
    if(gpr_global_initialize()!=GPR_OK)return false;
#endif
    unsigned handoff=(unsigned)gw_handoff();
    if(!handoff){IOLog("GIULIA WIFI: no valid enumerated/prepared handoff; PCIe resource ownership unavailable\n");return false;}
    r=(giulia_wifi_runtime *)IOMallocZero(sizeof(*r));if(!r)return false;r->owner=this;r->lock=IOLockAlloc();if(!r->lock)return false;
    r->handoff_mode=handoff;
    IORegistryEntry *chosen=IORegistryEntry::fromPath("/chosen",gIODTPlane);if(!chosen)return false;
    OSData *mac=OSDynamicCast(OSData,chosen->getProperty("mac-address-wifi0"));
    bool valid=mac&&mac->getLength()==6;if(valid)memcpy(r->mac,mac->getBytesNoCopy(),6);chosen->release();if(!valid)return false;
    retain();__atomic_store_n(&r->worker_running,1u,__ATOMIC_RELEASE);
    thread_t t; kern_return_t kr=kernel_thread_start(gw_worker,r,&t);
    if(kr!=KERN_SUCCESS){__atomic_store_n(&r->worker_running,0u,__ATOMIC_RELEASE);release();return false;}
    thread_deallocate(t);return true;
}
void IO80211Controller::stop(IOService *provider) {
    if(r){__atomic_store_n(&r->stopping,1u,__ATOMIC_RELEASE);
        while(__atomic_load_n(&r->worker_running,__ATOMIC_ACQUIRE))IOSleep(5);}
    IONetworkController::stop(provider);
}
void IO80211Controller::free(void) {
    /* An uncertain QMP channel keeps its callback context/owner token alive,
     * independently of the PCIe arena already reclaimed by gw_shutdown. */
    if(r && !r->quarantine && !r->mhi.quarantined && !r->translation.quarantined && !r->interface && !r->qmp_retained) {
        OSSafeReleaseNULL(r->arena);OSSafeReleaseNULL(r->tables);
        OSSafeReleaseNULL(r->firmware_map);OSSafeReleaseNULL(r->firmware_memory);
        gw_unmap_regions(r);
        if(r->lock)IOLockFree(r->lock);IOFree(r,sizeof(*r));r=NULL;
    }
    IONetworkController::free();
}
static void gn_detached(ifnet_t interface) {
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)ifnet_softc(interface);
    r->interface=NULL;ifnet_release(interface);r->owner->release();
}
static errno_t gn_output(ifnet_t interface,mbuf_t packet) {
    if(!packet)return EINVAL;
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)ifnet_softc(interface);size_t bytes=mbuf_pkthdr_len(packet);
    errno_t error=ENETDOWN;uint8_t frame[GWN_FRAME_BYTES];
    if(!r || bytes<14 || bytes>sizeof(frame))error=EMSGSIZE;
    else if(mbuf_copydata(packet,0,bytes,frame))error=EINVAL;
    else {
        IOLockLock(r->lock);
        if(r->ready && r->powered && r->network_available && r->dp.authorized &&
           !r->disconnect_pending && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE)) {
            /* Kernel RSN owns EAPOL; user data cannot impersonate its exchange. */
            error=frame[12]==0x88 && frame[13]==0x8e?EACCES:gwn_enqueue(&r->tx_queue,frame,bytes)?0:ENOBUFS;
            if(!error)r->idle_clean=0;
        }
        IOLockUnlock(r->lock);
    }
    mbuf_freem(packet);return error;
}
static errno_t gn_ioctl(ifnet_t interface,unsigned long command,void *data) {
    if(!interface)return ENXIO;
    giulia_wifi_runtime *r=(giulia_wifi_runtime *)ifnet_softc(interface);
    if(!r || !r->lock)return ENXIO;
    errno_t err=EOPNOTSUPP;
    /* ether_ioctl is an EOPNOTSUPP stub in this XNU version. The driver
     * must implement the address/MTU/multicast callbacks used by IP setup. */
    if(command==SIOCSIFADDR)err=ifnet_set_flags(interface,IFF_UP,IFF_UP);
    else if(command==SIOCSIFMTU || command==SIOCGIFDEVMTU) {
        if(!data)err=EINVAL;
        else {
            struct ifreq *request=(struct ifreq *)data;
            if(command==SIOCSIFMTU) {
                if(request->ifr_mtu<IF_MINMTU || request->ifr_mtu>1500)err=EINVAL;
                else err=ifnet_set_mtu(interface,(unsigned)request->ifr_mtu);
            } else {
                request->ifr_devmtu.ifdm_current=(int)ifnet_mtu(interface);
                request->ifr_devmtu.ifdm_min=IF_MINMTU;request->ifr_devmtu.ifdm_max=1500;err=0;
            }
        }
    }
    /* The configured RX filter admits all multicast/broadcast data. BSD
     * owns group membership and Ethernet protocol demux; no FW list to edit. */
    else if(command==SIOCADDMULTI || command==SIOCDELMULTI)err=0;
    else if(command==SIOCGIFMEDIA32 || command==SIOCGIFMEDIA64){struct ifmediareq *m=(struct ifmediareq *)data;
        if(!m)err=EINVAL;
        else {
            IOLockLock(r->lock);unsigned active=r->ready && r->powered && r->network_available && r->dp.authorized &&
                !r->disconnect_pending && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE);IOLockUnlock(r->lock);
            m->ifm_current=IFM_IEEE80211|IFM_AUTO;m->ifm_active=m->ifm_current;
            m->ifm_mask=0;m->ifm_status=IFM_AVALID|(active?IFM_ACTIVE:0);m->ifm_count=0;err=0;
        }
    }
    else if(command==SIOCSIFMEDIA) {
        if(!data)err=EINVAL;
        else err=((struct ifreq *)data)->ifr_media==(IFM_IEEE80211|IFM_AUTO)?0:EOPNOTSUPP;
    }
    else if(command==SIOCSIFFLAGS) {
        if(!(ifnet_flags(interface)&IFF_UP)) {
            IOLockLock(r->lock);r->idle_clean=0;r->disconnect_pending=3;(void)gt_port(r,r->dp.peer_id,0);
            gn_forget_profile(r);gwn_clear(&r->tx_queue,sizeof(r->tx_queue));IOLockUnlock(r->lock);
            err=ifnet_set_flags(interface,0,IFF_RUNNING);
        } else {
            IOLockLock(r->lock);
            unsigned run=r->ready && r->powered && r->network_available && r->dp.authorized &&
                !r->disconnect_pending && !__atomic_load_n(&r->stopping,__ATOMIC_ACQUIRE);
            IOLockUnlock(r->lock);
            err=run?ifnet_set_flags(interface,IFF_RUNNING,IFF_RUNNING):0;
        }
    }
    unsigned seq=__atomic_fetch_add(&r->ioctl_log_count,1u,__ATOMIC_RELAXED);
    if(seq<8)IOLog("GIULIA WIFI IOCTL: seq=%u cmd=0x%lx flags=0x%x err=%d\n",
        seq,command,(unsigned)ifnet_flags(interface),(int)err);
    return err;
}
bool IO80211Controller::publishInterface() {
    static const uint8_t broadcast[6]={255,255,255,255,255,255};struct ifnet_init_eparams p;bzero(&p,sizeof(p));
    p.ver=IFNET_INIT_CURRENT_VERSION;p.len=sizeof(p);p.flags=IFNET_INIT_LEGACY;p.name="en";p.unit=0;p.family=IFNET_FAMILY_ETHERNET;
    p.type=IFT_ETHER;p.subfamily=IFNET_SUBFAMILY_WIFI;p.output=gn_output;p.demux=ether_demux;p.add_proto=ether_add_proto;p.del_proto=ether_del_proto;
    p.check_multi=ether_check_multi;p.framer_extended=ether_frameout_extended;p.ioctl=gn_ioctl;p.detach=gn_detached;p.softc=r;p.broadcast_addr=broadcast;p.broadcast_len=6;
    if(ifnet_allocate_extended(&p,&r->interface))return false;
    struct sockaddr_dl address;bzero(&address,sizeof(address));address.sdl_len=sizeof(address);address.sdl_family=AF_LINK;address.sdl_type=IFT_ETHER;
    address.sdl_alen=6;memcpy(address.sdl_data,r->mac,6);
    if(ifnet_attach(r->interface,&address)){ifnet_release(r->interface);r->interface=NULL;return false;}
    retain(); /* ifnet callbacks keep this provider alive until gn_detached. */
    (void)ifnet_set_lladdr(r->interface,r->mac,6);(void)ifnet_set_mtu(r->interface,1500);
    (void)ifnet_set_addrlen(r->interface,6);(void)ifnet_set_hdrlen(r->interface,14);
    (void)ifnet_set_flags(r->interface,IFF_BROADCAST|IFF_SIMPLEX|IFF_MULTICAST,0xffff);
    setProperty(kIOUserClientClassKey,"GiuliaWiFiUserClient");setProperty("IOInterfaceName","en0");setProperty("IOBSDName","en0");
    setProperty("IOMACAddress",r->mac,6);setProperty("IOInterfaceUnit",0ULL,32);setProperty("IOInterfaceType",IFT_ETHER,32);
    setProperty("IO80211InterfaceRole","Infrastructure");setProperty("IO80211CountryCode","CN");setProperty("GiuliaPassiveScan",true);
    setProperty("GiuliaStationTransport",r->network_available!=0);
    IO80211Interface *interface=new IO80211Interface;
    if(!interface)return false;
    if(!interface->init() || !interface->attach(this)){interface->release();return false;}
    if(!interface->start(this)){interface->detach(this);interface->release();return false;}
    r->service=interface;
    interface->setProperty("IOBSDName","en0");interface->setProperty("IOInterfaceName","en0");interface->setProperty("IOInterfaceUnit",0ULL,32);
    interface->setProperty("IOMACAddress",r->mac,6);interface->setProperty("IO80211InterfaceRole","Infrastructure");
    interface->setProperty(kIOUserClientClassKey,"GiuliaWiFiUserClient");interface->registerService();registerService();return true;
}
IOReturn IO80211Controller::query(const struct gwi_request &q,void *output,size_t *bytes,struct gwi_cursor *cursor) {
    if(!bytes)return kIOReturnBadArgument;
    if(!cursor || q.set>1 || (q.bytes && !q.data)){*bytes=0;return kIOReturnBadArgument;}
    if(!r || !r->lock){*bytes=0;return kIOReturnNotReady;}
    IOLockLock(r->lock);
    int handled=0,status=GWI_NOT_READY;
    if(!r->ready)*bytes=0;
    else {
        status=gn_query(r,q,output,bytes,&handled);
        if(!handled){struct gwi_state state={r->ready,r->powered,r->scan_pending,&r->wmi};
            status=gwi_query(&state,&q,output,bytes,cursor,gw_now(NULL));
            if(status==GWI_OK){r->powered=state.powered;r->scan_pending=state.scan_pending;
                if(q.set && q.type==GWI_POWER && !r->powered && r->network_available) {
                    r->idle_clean=0;r->disconnect_pending=3;(void)gt_port(r,r->dp.peer_id,0);
                    gn_forget_profile(r);
                    gwn_clear(&r->tx_queue,sizeof(r->tx_queue));
                }}}
    }
    IOLockUnlock(r->lock);
    switch(status) {
    case GWI_OK:return kIOReturnSuccess;
    case GWI_ARGUMENT:return kIOReturnBadArgument;
    case GWI_UNSUPPORTED:return kIOReturnUnsupported;
    case GWI_NOT_READY:return kIOReturnNotReady;
    case GWI_BUSY:return kIOReturnBusy;
    case GWI_END:return (IOReturn)0xe0820446u;
    default:return kIOReturnError;
    }
}
static void gw_free_request(uint8_t *p,size_t bytes) {
    if(p){gwn_clear(p,bytes);IOFreeData(p,bytes);}
}
static unsigned gw_uc_open_logs,gw_uc_req_logs;
static unsigned gw_uc_open_count(void){return __atomic_load_n(&gw_uc_open_logs,__ATOMIC_RELAXED);}
static unsigned gw_uc_req_count(void){return __atomic_load_n(&gw_uc_req_logs,__ATOMIC_RELAXED);}
class GiuliaWiFiUserClient : public IOUserClient {
    OSDeclareDefaultStructors(GiuliaWiFiUserClient);
    struct gwi_cursor cursor;
    IOLock *request_lock;
    IOReturn performRequest(uint32_t,IOExternalMethodArguments *) __attribute__((noinline));
public:
    bool initWithTask(task_t,void *,UInt32) APPLE_KEXT_OVERRIDE;
    void free(void) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,IOExternalMethodDispatch *,OSObject *,void *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(GiuliaWiFiUserClient,IOUserClient);
bool GiuliaWiFiUserClient::initWithTask(task_t t,void *security,UInt32 type) {
    request_lock=NULL;bzero(&cursor,sizeof(cursor));
    bool ok=type==0 && IOUserClient::initWithTask(t,security,type);
    if(ok){request_lock=IOLockAlloc();ok=request_lock!=NULL;}
    unsigned open_seq=__atomic_fetch_add(&gw_uc_open_logs,1u,__ATOMIC_RELAXED);
    if(open_seq<16)IOLog("GIULIA WIFI UC: open seq=%u type=%u ok=%u\n",open_seq,(unsigned)type,(unsigned)ok);
    return ok;
}
void GiuliaWiFiUserClient::free(void) {
    if(request_lock){IOLockFree(request_lock);request_lock=NULL;}
    IOUserClient::free();
}
IOReturn GiuliaWiFiUserClient::clientClose(void){terminate();return kIOReturnSuccess;}
IOReturn GiuliaWiFiUserClient::externalMethod(uint32_t selector,IOExternalMethodArguments *a,IOExternalMethodDispatch *,OSObject *,void *) {
    if(!request_lock){if(a){a->structureOutputSize=0;a->structureOutputDescriptorSize=0;}return kIOReturnNotReady;}
    IOLockLock(request_lock);
    IOReturn result=performRequest(selector,a);
    IOLockUnlock(request_lock);return result;
}
IOReturn GiuliaWiFiUserClient::performRequest(uint32_t selector,IOExternalMethodArguments *a) {
    if(!a)return kIOReturnBadArgument;
    size_t direct_capacity=a->structureOutputSize;
    a->structureOutputSize=0;
    a->structureOutputDescriptorSize=0;
    unsigned req_seq=__atomic_fetch_add(&gw_uc_req_logs,1u,__ATOMIC_RELAXED);
    if(!req_seq)IOLog("GIULIA WIFI UC: first sel=%u in_md=%u in_sz=%lu out_md=%u out_sz=%lu\n",
        (unsigned)selector,(unsigned)(a->structureInputDescriptor!=NULL),
        (unsigned long)(a->structureInputDescriptor?a->structureInputDescriptor->getLength():a->structureInputSize),
        (unsigned)(a->structureOutputDescriptor!=NULL),
        (unsigned long)(a->structureOutputDescriptor?a->structureOutputDescriptor->getLength():direct_capacity));
    if(a->scalarInputCount || a->scalarOutputCount)return kIOReturnBadArgument;
    if(selector==1 || selector==5) {
        if(a->structureInputSize || a->structureInputDescriptor || direct_capacity!=1 || !a->structureOutput || a->structureOutputDescriptor)return kIOReturnBadArgument;
        *(uint8_t *)a->structureOutput=selector==1?1:0;a->structureOutputSize=1;
        if(req_seq<64)IOLog("GIULIA WIFI UC: req seq=%u sel=%u res=0x0 used=1\n",req_seq,(unsigned)selector);
        return kIOReturnSuccess; /* verified PF_SYSTEM notification fallback */
    }
    if(selector!=0)return kIOReturnUnsupported;
    if(a->structureOutputDescriptor && direct_capacity)return kIOReturnBadArgument;
    size_t n=a->structureInputDescriptor?a->structureInputDescriptor->getLength():a->structureInputSize;
    size_t out=a->structureOutputDescriptor?a->structureOutputDescriptor->getLength():direct_capacity;
    if((n!=GWI_GET_BYTES&&n!=GWI_SET_BYTES) || out>GWI_SET_CAPACITY ||
       (!a->structureInputDescriptor && !a->structureInput) ||
       (!a->structureOutputDescriptor && out && !a->structureOutput))return kIOReturnBadArgument;
    uint8_t *input=(uint8_t *)IOMallocData(n);if(!input)return kIOReturnNoMemory;
    if(a->structureInputDescriptor) {
        /* XNU is_io_connect_method creates user-task OOL descriptors unwired
         * (_wireCount == 0). readBytes() panics unless prepared first. */
        IOReturn prep=a->structureInputDescriptor->prepare(kIODirectionOut);
        if(prep!=kIOReturnSuccess){
            if(req_seq<64)IOLog("GIULIA WIFI UC: input prepare fail seq=%u err=0x%x\n",req_seq,(unsigned)prep);
            gw_free_request(input,n);return prep;
        }
        IOByteCount got=a->structureInputDescriptor->readBytes(0,input,n);
        (void)a->structureInputDescriptor->complete(kIODirectionOut);
        if(got!=n){gw_free_request(input,n);return kIOReturnBadArgument;}
    }else memcpy(input,a->structureInput,n);
    struct gwi_request q;if(!gwi_decode(input,n,&q) || (!q.set && out>GWI_GET_CAPACITY)){
        gw_free_request(input,n);return kIOReturnBadArgument;}
    IO80211Controller *provider=OSDynamicCast(IO80211Controller,getProvider());
    if(!provider && getProvider())provider=OSDynamicCast(IO80211Controller,getProvider()->getProvider());
    if(!provider){gw_free_request(input,n);return kIOReturnNotReady;}
    uint8_t *buffer=out?(uint8_t *)IOMallocZeroData(out):NULL;
    if(out&&!buffer){gw_free_request(input,n);return kIOReturnNoMemory;}
    struct gwi_cursor next_cursor=cursor;
    size_t used=out;IOReturn result=provider->query(q,buffer,&used,&next_cursor);
    if(result==kIOReturnSuccess && used>out)result=kIOReturnBadArgument;
    if(result==kIOReturnSuccess && used) {
        if(a->structureOutputDescriptor){
            IOReturn prep=a->structureOutputDescriptor->prepare(kIODirectionIn);
            if(prep!=kIOReturnSuccess){
                if(req_seq<64)IOLog("GIULIA WIFI UC: output prepare fail seq=%u err=0x%x\n",req_seq,(unsigned)prep);
                result=prep;
            } else {
                IOByteCount wrote=a->structureOutputDescriptor->writeBytes(0,buffer,used);
                (void)a->structureOutputDescriptor->complete(kIODirectionIn);
                if(wrote!=used)result=kIOReturnBadArgument;
            }
        }
        else memcpy(a->structureOutput,buffer,used);
    }
    if(result==kIOReturnSuccess){
        cursor=next_cursor;
        /* XNU returns structureOutputSize via the 4096-byte inband reply and
         * structureOutputDescriptorSize via the OOL output count. Never write
         * an OOL byte count into structureOutputSize. */
        if(a->structureOutputDescriptor)a->structureOutputDescriptorSize=(uint32_t)used;
        else a->structureOutputSize=(uint32_t)used;
    }
    if(req_seq<64)IOLog("GIULIA WIFI UC: req seq=%u sel=0 set=%u type=%u val=0x%x qb=%lu in=%lu out=%lu used=%lu md=%u:%u res=0x%x\n",
        req_seq,q.set,q.type,q.value,(unsigned long)q.bytes,(unsigned long)n,(unsigned long)out,(unsigned long)used,
        (unsigned)(a->structureInputDescriptor!=NULL),(unsigned)(a->structureOutputDescriptor!=NULL),
        (unsigned)result);
    if(buffer)gw_free_request(buffer,out);gw_free_request(input,n);return result;
}
#endif
