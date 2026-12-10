/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Firmware regulatory rules: Linux v6.12 ath12k/wmi.{h,c}; legacy layout
 * retained in ath11k/wmi.h. This table grants no permission without a valid
 * firmware event for the configured CN domain. Only 20 MHz 2.4/5 GHz is used.
 */
#ifndef GIULIA_WIFI_REGULATORY_H
#define GIULIA_WIFI_REGULATORY_H
#include "giulia_wifi_qmi.h"
#define GWREG_RULES 20u
enum gwreg_reason {
    GWREG_REASON_NONE=0,GWREG_REASON_HEADER,GWREG_REASON_FIXED_LEN,GWREG_REASON_NO_ARRAY,
    GWREG_REASON_STATUS,GWREG_REASON_NUM_PHY,GWREG_REASON_COUNTRY,GWREG_REASON_COUNTS,
    GWREG_REASON_6G_COUNT,GWREG_REASON_ARRAY_SIZE,GWREG_REASON_BW,GWREG_REASON_RULE_HDR,
    GWREG_REASON_RULE_VAL
};
struct gwreg_rule {unsigned start,end,bandwidth,power,gain,flags;};
struct gwreg_state {
    unsigned valid,error,count,min_bw[2],max_bw[2],generation;
    unsigned last_reason,last_fixed,last_array,last_status,last_num_phy,last_n2,last_n5;
    unsigned last_tag0,last_len0,last_bad_idx,last_bad_val;
    uint8_t country[2],last_cc[2];struct gwreg_rule rules[GWREG_RULES];
};
static inline int gwreg_fail_at(struct gwreg_state *s,unsigned reason,unsigned idx,unsigned val) {
    s->last_reason=reason;s->last_bad_idx=idx;s->last_bad_val=val;return 0;
}
static inline const uint8_t *gwreg_field(const uint8_t *p,size_t n,unsigned wanted,size_t *bytes) {
    const uint8_t *result=NULL;*bytes=0;
    while(n){if(n<4)return NULL;unsigned len=gwq_u16(p),tag=gwq_u16(p+2);if(len>n-4)return NULL;
        if(tag==wanted){if(result)return NULL;result=p+4;*bytes=len;}p+=len+4;n-=len+4;}
    return result;
}
/* WMI_REG_CHAN_LIST_CC{_EXT}_EVENT carries multiple ARRAY_STRUCT TLVs
 * (reg_rule_array followed by priority/FCC/additional/meta arrays on WCN7850).
 * Validate the entire TLV stream and select the first matching array. */
static inline const uint8_t *gwreg_first_field(const uint8_t *p,size_t n,unsigned wanted,size_t *bytes) {
    const uint8_t *result=NULL;*bytes=0;
    while(n){if(n<4)return NULL;unsigned len=gwq_u16(p),tag=gwq_u16(p+2);if(len>n-4)return NULL;
        if(tag==wanted && !result){result=p+4;*bytes=len;}p+=len+4;n-=len+4;}
    return result;
}
static inline int gwreg_receive(struct gwreg_state *s,unsigned event,const uint8_t *p,size_t n) {
    if(!s || !p || (event!=0x3a001 && event!=0x3a003))return 0;
    size_t fixed=0,array=0;unsigned ext=event==0x3a003;
    const uint8_t *header=gwreg_field(p,n,ext?938:609,&fixed);
    const uint8_t *rules=gwreg_first_field(p,n,18,&array);
    /* This driver owns only PHY 0; events for another PHY do not replace it. */
    if(header && fixed>=8 && gwq_u32(header+4))return 0;
    s->valid=0;s->error=1;s->generation++;
    s->last_reason=GWREG_REASON_NONE;s->last_fixed=(unsigned)fixed;s->last_array=(unsigned)array;
    s->last_status=0;s->last_num_phy=0;s->last_n2=0;s->last_n5=0;
    s->last_tag0=0;s->last_len0=0;s->last_bad_idx=0;s->last_bad_val=0;
    s->last_cc[0]=0;s->last_cc[1]=0;
    if(!header)return gwreg_fail_at(s,GWREG_REASON_HEADER,0,(unsigned)n);
    if(fixed>=16u) {
        s->last_status=gwq_u32(header);s->last_cc[0]=header[8];s->last_cc[1]=header[9];
        s->last_num_phy=gwq_u32(header+12);
    }
    if(fixed<(ext?312u:56u))return gwreg_fail_at(s,GWREG_REASON_FIXED_LEN,0,(unsigned)fixed);
    s->last_n2=gwq_u32(header+48);s->last_n5=gwq_u32(header+52);
    if(!rules)return gwreg_fail_at(s,GWREG_REASON_NO_ARRAY,0,(unsigned)n);
    if(s->last_status)return gwreg_fail_at(s,GWREG_REASON_STATUS,0,s->last_status);
    if(!s->last_num_phy || s->last_num_phy>8)return gwreg_fail_at(s,GWREG_REASON_NUM_PHY,0,s->last_num_phy);
    if(header[8]!='C' || header[9]!='N')return gwreg_fail_at(s,GWREG_REASON_COUNTRY,0,(unsigned)header[8]|((unsigned)header[9]<<8));
    unsigned n2=s->last_n2,n5=s->last_n5,total=n2+n5;
    if(n2>10 || n5>10 || !total)return gwreg_fail_at(s,GWREG_REASON_COUNTS,n2,n5);
    if(ext) {
        for(unsigned at=252;at<312;at+=4) {
            unsigned count=gwq_u32(header+at);
            if(count>5)return gwreg_fail_at(s,GWREG_REASON_6G_COUNT,at,count);
            total+=count;
        }
    }
    unsigned stride=ext?20:16;
    if(total>95 || array<(size_t)total*stride || (array%stride)!=0)return gwreg_fail_at(s,GWREG_REASON_ARRAY_SIZE,total,(unsigned)array);
    unsigned array_count=(unsigned)(array/stride);
    if(array_count>128)return gwreg_fail_at(s,GWREG_REASON_ARRAY_SIZE,total,array_count);
    struct gwreg_state candidate;
    for(size_t i=0;i<sizeof(candidate);i++)((uint8_t *)&candidate)[i]=0;
    candidate.generation=s->generation;
    candidate.last_fixed=s->last_fixed;candidate.last_array=s->last_array;
    candidate.last_status=s->last_status;candidate.last_num_phy=s->last_num_phy;
    candidate.last_n2=n2;candidate.last_n5=n5;
    candidate.last_cc[0]=s->last_cc[0];candidate.last_cc[1]=s->last_cc[1];
    candidate.country[0]='C';candidate.country[1]='N';candidate.count=n2+n5;
    for(unsigned band=0;band<2;band++) {
        candidate.min_bw[band]=gwq_u32(header+32+band*8);candidate.max_bw[band]=gwq_u32(header+36+band*8);
        /* Firmware regdb.bin leaves min_bw=0 on domains without a floor (e.g.
         * live Ace 5 CN 2.4 GHz reports min_bw=0, max_bw=40); match ath12k. */
        if((band?n5:n2) && (!candidate.max_bw[band] || candidate.min_bw[band]>candidate.max_bw[band]))
            return gwreg_fail_at(s,GWREG_REASON_BW,band,(candidate.min_bw[band]<<16)|(candidate.max_bw[band]&0xffffu));
    }
    for(unsigned i=0;i<array_count;i++) {
        const uint8_t *r=rules+i*stride;
        unsigned rlen=gwq_u16(r),rtag=gwq_u16(r+2);
        if(i==0){s->last_len0=rlen;s->last_tag0=rtag;candidate.last_len0=rlen;candidate.last_tag0=rtag;}
        /* WCN7850 kiwi_v2 amss20.bin (0x019ab9e0) stamps tag 608 (0x260) with
         * len=16 on wmi_regulatory_rule_ext_struct entries inside 0x3a003,
         * whereas upstream headers define tag 937 (0x3a9). Accept both for ext
         * while strictly enforcing stride-4 length and tag 608 for 0x3a001. */
        if(rlen!=stride-4 || (rtag!=608 && (!ext || rtag!=937)))
            return gwreg_fail_at(s,GWREG_REASON_RULE_HDR,i,(rtag<<16)|rlen);
        if(i>=candidate.count)continue; /* 6 GHz is validated, never enabled. */
        struct gwreg_rule *out=&candidate.rules[i];uint32_t freq=gwq_u32(r+4),power=gwq_u32(r+8);
        out->start=freq&0xffff;out->end=freq>>16;out->bandwidth=power&0xffff;
        out->power=(power>>16)&255;out->gain=power>>24;out->flags=gwq_u32(r+12)&0xffff;
        if(out->start>=out->end || !out->bandwidth || out->power>127 || out->gain>127)
            return gwreg_fail_at(s,GWREG_REASON_RULE_VAL,i,power);
        /* PSD-only constraints require additional calculations; no 6 GHz
         * rule or PSD constraint can authorize this legacy transmit path.
         * OnePlus fw-api defines WMI_REG_RULE_PSD_FLAG at bit 0. */
        if(ext && (gwq_u32(r+16)&5u))out->flags|=1;
    }
    candidate.valid=1;candidate.error=0;*s=candidate;return 1;
}
static inline int gwreg_channel(const struct gwreg_state *s,unsigned frequency,
    unsigned *power,unsigned *gain) {
    if(!s || !s->valid || !power || !gain || s->count>GWREG_RULES ||
       !((frequency>=2412 && frequency<=2472 && !((frequency-2412)%5)) ||
         (frequency>=5180 && frequency<=5825 && !((frequency-5000)%5))))return 0;
    unsigned band=frequency>=3000,allowed=0,p=255,g=255;
    if(s->min_bw[band]>20 || s->max_bw[band]<20)return 0;
    for(unsigned i=0;i<s->count;i++) {
        const struct gwreg_rule *r=&s->rules[i];
        if(frequency-10<r->start || frequency+10>r->end)continue;
        /* Disabled, NO_IR, radar, NO_OFDM, indoor-only (environment is not
         * established), and NO_20MHz are not legal active TX permissions. */
        if(r->bandwidth<20 || (r->flags&(1|2|8|64|512|2048)))return 0;
        if(r->power*2<p)p=r->power*2;if(r->gain*2<g)g=r->gain*2;allowed=1;
    }
    if(!allowed)return 0;*power=p;*gain=g;return 1;
}
#endif
