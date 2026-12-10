/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 DSI0 inherited command FIFO. Proven transaction:
 * scripts/panel-display-terminal.py, DCS 28/29, controller 0xae94000.
 * Optional deep-sleep sequence (giulia_display_sleep=1) uses stock AA577
 * runtime.dtb timings: off = 0x28(20ms) + 0x10(120ms); wake = 0x11(120ms) +
 * 0x35 00 + 0x53 20 + 0x29(20ms) (~141ms wake).
 * The caller serializes the bus and owns the inherited splash display.
 */
#ifndef GIULIA_DISPLAY_POWER_H
#define GIULIA_DISPLAY_POWER_H
#include <stdint.h>
enum { GDP_OK, GDP_ARGUMENT, GDP_UNSUPPORTED, GDP_BUSY, GDP_IO,
       GDP_TIMEOUT, GDP_ACK, GDP_RESTORE, GDP_FROZEN };
struct gdp_io {
    void *cookie;
    uint32_t (*read)(void *,unsigned);
    void (*write)(void *,unsigned,uint32_t);
    void (*delay_us)(void *,unsigned);
};
struct gdp_state {
    unsigned known,on,requested,error,frozen,requests,transitions;
    uint32_t status,interrupts,ack;
    unsigned sleeping;
};
/* DSI0 v2.5/v2.8: only DMA_DONE is acknowledged here. Other W1C status fields
 * must be written zero while their interrupt-enable fields are retained. */
#define GDP_IRQ_STATUS_MASK 0x55115501u
static inline void gdp_ack_done(const struct gdp_io *io,uint32_t irq)
{io->write(io->cookie,0x110,(irq&~GDP_IRQ_STATUS_MASK)|1u);}
static inline int gdp_restore(const struct gdp_io *io,const uint32_t saved[3])
{
    io->write(io->cookie,0x15c,0);
    io->write(io->cookie,0x1ec,1);io->delay_us(io->cookie,1);io->write(io->cookie,0x1ec,0);
    const unsigned offsets[3]={0x3c,0x4c,0x15c};
    for(unsigned i=0;i<3;i++)io->write(io->cookie,offsets[i],saved[i]);
    for(unsigned i=0;i<3;i++)if(io->read(io->cookie,offsets[i])!=saved[i])return GDP_RESTORE;
    return GDP_OK;
}
/* Transmit one DCS command through the inherited DSI0 TPG command FIFO:
 *   dt=0x05 (len=1): short write without parameter (0x28, 0x29, 0x10, 0x11)
 *   dt=0x15 (len=2): short write with 1 parameter (0x35 00, 0x53 20)
 *   dt=0x39 (len=1..4): long write (e.g. 0x51 hi lo DBV, 0xff 5a a5 xx)
 */
static inline int gdp_send_dcs(const struct gdp_io *io,struct gdp_state *s,
    uint8_t dt,const uint8_t *payload,unsigned len,unsigned *acked)
{
    if(acked)*acked=0;
    if(!io || !s || !io->read || !io->write || !io->delay_us || !payload)return GDP_ARGUMENT;
    uint32_t w0=0,w1=0,dma_len=4u;
    if(dt==0x05u) {
        if(len!=1u)return GDP_ARGUMENT;
        w0=0x80050000u|(uint32_t)payload[0];
    } else if(dt==0x15u) {
        if(len!=2u)return GDP_ARGUMENT;
        w0=0x80150000u|((uint32_t)payload[1]<<8)|(uint32_t)payload[0];
    } else if(dt==0x39u) {
        if(len<1u || len>4u)return GDP_ARGUMENT;
        w0=0xc0390000u|len;
        w1=0xffffffffu;
        for(unsigned k=0;k<len;k++) {
            w1&=~(0xffu<<(k*8u));
            w1|=(uint32_t)payload[k]<<(k*8u);
        }
        dma_len=8u;
    } else return GDP_ARGUMENT;
    if(s->frozen)return (int)(s->error=GDP_FROZEN);
    if(io->read(io->cookie,4)!=0x1f5)return (int)(s->error=GDP_UNSUPPORTED);
    s->status=io->read(io->cookie,8);
    uint32_t fifo=io->read(io->cookie,0x15c),trigger=io->read(io->cookie,0x84);
    if(s->status==0xffffffff || fifo==0xffffffff || trigger==0xffffffff)return (int)(s->error=GDP_IO);
    if((s->status&2) || fifo)return (int)(s->error=GDP_BUSY);
    if((trigger&15)!=4)return (int)(s->error=GDP_UNSUPPORTED);
    uint32_t saved[3]={io->read(io->cookie,0x3c),io->read(io->cookie,0x4c),fifo};
    if(saved[0]==0xffffffff || saved[1]==0xffffffff)return (int)(s->error=GDP_IO);
    s->interrupts=io->read(io->cookie,0x110);
    if(s->interrupts==0xffffffff)return (int)(s->error=GDP_IO);
    gdp_ack_done(io,s->interrupts);
    s->interrupts=io->read(io->cookie,0x110);
    if(s->interrupts==0xffffffff || (s->interrupts&1))return (int)(s->error=GDP_IO);
    io->write(io->cookie,0x1ec,1);io->delay_us(io->cookie,1);io->write(io->cookie,0x1ec,0);
    io->write(io->cookie,0x15c,0x30006);
    io->write(io->cookie,0x17c,w0);
    io->write(io->cookie,0x17c,w1);
    io->write(io->cookie,0x3c,(saved[0]&~0xc0000000u)|0x14000000u);
    io->write(io->cookie,0x4c,dma_len);
    if(io->read(io->cookie,0x15c)!=0x30006 || io->read(io->cookie,0x4c)!=dma_len ||
       io->read(io->cookie,0x3c)!=((saved[0]&~0xc0000000u)|0x14000000u)) {
        int cleanup=gdp_restore(io,saved);if(cleanup)s->frozen=1;
        return (int)(s->error=cleanup?cleanup:GDP_IO);
    }
    s->known=0;io->write(io->cookie,0x90,1);
    unsigned completed=0;
    for(unsigned i=0;i<10000;i++) {
        s->interrupts=io->read(io->cookie,0x110);
        s->status=io->read(io->cookie,8);
        if(s->interrupts==0xffffffff || s->status==0xffffffff)break;
        if((s->interrupts&1) && !(s->status&2)){completed=1;break;}
        io->delay_us(io->cookie,10);
    }
    int error=GDP_OK;
    if(!completed) {
        error=(s->interrupts==0xffffffff || s->status==0xffffffff)?GDP_IO:GDP_TIMEOUT;
        s->frozen=1;
    } else {
        s->ack=io->read(io->cookie,0x68);
        if(s->ack==0xffffffff)error=GDP_IO;
        else if(s->ack)error=GDP_ACK;
        else if(acked)*acked=1u;
        if(!error) {
            gdp_ack_done(io,s->interrupts);
            s->interrupts=io->read(io->cookie,0x110);
            if(s->interrupts==0xffffffff || (s->interrupts&1))error=GDP_IO;
        }
        if(error)s->frozen=1;
    }
    /* Unknown activity is a fail-stop condition: do not reset a FIFO or
     * restore borrowed control registers underneath an in-flight command. */
    s->status=io->read(io->cookie,8);
    if(s->status==0xffffffff || (s->status&2))s->frozen=1;
    else if(!s->frozen) {
        int cleanup=gdp_restore(io,saved);
        if(cleanup){s->frozen=1;if(!error)error=cleanup;}
    }
    s->error=(unsigned)error;return error;
}
static inline int gdp_power_mode(const struct gdp_io *io,struct gdp_state *s,
    unsigned on,unsigned deep_sleep)
{
    if(!io || !s || !io->read || !io->write || !io->delay_us || on>1 || deep_sleep>1)return GDP_ARGUMENT;
    s->requests++;s->requested=on;
    if(s->frozen)return (int)(s->error=GDP_FROZEN);
    if(s->known && s->on==on)return (int)(s->error=GDP_OK);
    int error=GDP_OK;
    unsigned acked=0;
    if(!deep_sleep) {
        const uint8_t cmd=on?0x29u:0x28u;
        error=gdp_send_dcs(io,s,0x05u,&cmd,1u,&acked);
        if(acked){s->known=1;s->on=on;s->transitions++;}
        s->error=(unsigned)error;return error;
    }
    if(!on) {
        const uint8_t dispoff=0x28u,slpin=0x10u;
        error=gdp_send_dcs(io,s,0x05u,&dispoff,1u,&acked);
        if(error)return error;
        io->delay_us(io->cookie,20000u);
        error=gdp_send_dcs(io,s,0x05u,&slpin,1u,&acked);
        if(acked){s->sleeping=1u;s->known=1u;s->on=0u;s->transitions++;}
        if(!error)io->delay_us(io->cookie,120000u);
        return error;
    }
    if(s->sleeping) {
        const uint8_t slpout=0x11u,teon[2]={0x35u,0x00u},bctrl[2]={0x53u,0x20u};
        error=gdp_send_dcs(io,s,0x05u,&slpout,1u,&acked);
        if(acked)s->sleeping=0u;
        if(error)return error;
        io->delay_us(io->cookie,120000u);
        error=gdp_send_dcs(io,s,0x15u,teon,2u,&acked);
        if(error)return error;
        error=gdp_send_dcs(io,s,0x15u,bctrl,2u,&acked);
        if(error)return error;
    }
    const uint8_t dispon=0x29u;
    error=gdp_send_dcs(io,s,0x05u,&dispon,1u,&acked);
    if(acked){s->known=1u;s->on=1u;s->transitions++;}
    if(!error)io->delay_us(io->cookie,20000u);
    return error;
}
static inline int gdp_power(const struct gdp_io *io,struct gdp_state *s,unsigned on)
{return gdp_power_mode(io,s,on,0u);}
#endif
