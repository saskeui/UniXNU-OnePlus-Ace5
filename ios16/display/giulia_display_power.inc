/* Included after AppleCLCD. Only iOS display-power requests call this path. */
#include "../common/giulia_input_provider.h"
extern "C" vm_offset_t ml_io_map(vm_offset_t,vm_size_t);
static volatile unsigned giulia_panel_off_flag;
#define GIULIA_DISPLAY_WAKE_SLOTS 4u
static void (*giulia_panel_wake_cbs[GIULIA_DISPLAY_WAKE_SLOTS])(void);
static void (*giulia_panel_state_cbs[GIULIA_DISPLAY_WAKE_SLOTS])(int);
static void (*giulia_panel_backlight_wake_cb)(void);
extern "C" int giulia_display_is_off(void)
{return __atomic_load_n(&giulia_panel_off_flag,__ATOMIC_ACQUIRE)!=0u;}
extern "C" void giulia_display_register_wake(void (*callback)(void))
{
    if(!callback)return;
    for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
        if(__atomic_load_n(&giulia_panel_wake_cbs[i],__ATOMIC_ACQUIRE)==callback)return;
    }
    for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
        void (*expected)(void)=NULL;
        if(__atomic_compare_exchange_n(&giulia_panel_wake_cbs[i],&expected,callback,
                0,__ATOMIC_RELEASE,__ATOMIC_RELAXED))return;
    }
}
extern "C" void giulia_display_unregister_wake(void (*callback)(void))
{
    if(!callback)return;
    for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
        void (*expected)(void)=callback;
        (void)__atomic_compare_exchange_n(&giulia_panel_wake_cbs[i],&expected,
            (void (*)(void))NULL,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    }
}
extern "C" void giulia_display_register_power_state(void (*callback)(int))
{
    if(!callback)return;
    for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
        if(__atomic_load_n(&giulia_panel_state_cbs[i],__ATOMIC_ACQUIRE)==callback)return;
    }
    for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
        void (*expected)(int)=NULL;
        if(__atomic_compare_exchange_n(&giulia_panel_state_cbs[i],&expected,callback,
                0,__ATOMIC_RELEASE,__ATOMIC_RELAXED))return;
    }
}
extern "C" void giulia_display_unregister_power_state(void (*callback)(int))
{
    if(!callback)return;
    for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
        void (*expected)(int)=callback;
        (void)__atomic_compare_exchange_n(&giulia_panel_state_cbs[i],&expected,
            (void (*)(int))NULL,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    }
}
static inline __attribute__((unused)) void giulia_display_register_backlight_wake(void (*callback)(void))
{__atomic_store_n(&giulia_panel_backlight_wake_cb,callback,__ATOMIC_RELEASE);}
static uint32_t giulia_panel_read(void *context,unsigned offset)
{
    vm_offset_t addr=(vm_offset_t)context+offset;
#if defined(__aarch64__)
    uint32_t value;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(value) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return value;
#else
    uint32_t value=*(volatile uint32_t *)addr;
    __asm__ volatile("dsb sy" ::: "memory");
    return value;
#endif
}
static void giulia_panel_write(void *context,unsigned offset,uint32_t value)
{
    vm_offset_t addr=(vm_offset_t)context+offset;
#if defined(__aarch64__)
    __asm__ volatile("str %w0, [%1]" : : "r"(value), "r"(addr) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    *(volatile uint32_t *)addr=value;
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}
static void giulia_panel_delay(void *context,unsigned us)
{
    (void)context;
    if(us>=1000u)IOSleep(us/1000u);
    else IODelay(us);
}

IOReturn AppleCLCD::setDisplayPower(uint64_t requested)
{
    if(!fDisplayPowerLock || !fCaptureLock)return kIOReturnNotReady;
    IOLockLock(fDisplayPowerLock);
    IOLockLock(fCaptureLock);
    int error=GDP_IO;
    if(!fDisplayRegisters)fDisplayRegisters=ml_io_map(0x0ae94000,0x4000);
    if(fDisplayRegisters) {
        const struct gdp_io io={(void *)fDisplayRegisters,giulia_panel_read,
            giulia_panel_write,giulia_panel_delay};
        error=gdp_power_mode(&io,&fDisplayPower,requested!=0,fDisplaySleepMode);
        if(fDisplayPower.known) {
            fDisplayPowerOff=!fDisplayPower.on;
            __atomic_store_n(&giulia_panel_off_flag,fDisplayPowerOff?1u:0u,__ATOMIC_RELEASE);
        }
    }
    IOLockUnlock(fCaptureLock);
    if(fLock) {
        IOLockLock(fLock);
        fDarkStandby=fDisplayPowerOff;
        if(!error && requested)fDirty=true;
        IOLockUnlock(fLock);
    }
    if(!error && fDisplayPower.known) {
        int disp_on=fDisplayPower.on?1:0;
        for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
            void (*scb)(int)=__atomic_load_n(&giulia_panel_state_cbs[i],__ATOMIC_ACQUIRE);
            if(scb)scb(disp_on);
        }
    }
    if(!error && requested) {
        wakeVsyncFast();
        void (*bl_cb)(void)=__atomic_load_n(&giulia_panel_backlight_wake_cb,__ATOMIC_ACQUIRE);
        if(bl_cb)bl_cb();
        for(unsigned i=0;i<GIULIA_DISPLAY_WAKE_SLOTS;i++) {
            void (*cb)(void)=__atomic_load_n(&giulia_panel_wake_cbs[i],__ATOMIC_ACQUIRE);
            if(cb)cb();
        }
    }
    setProperty("GiuliaDisplayPowerRequested",requested,64);
    setProperty("GiuliaDisplayPowerKnown",fDisplayPower.known!=0);
    setProperty("GiuliaDisplayPowerOn",fDisplayPower.on!=0);
    setProperty("GiuliaDisplayPowerSleep",fDisplaySleepMode!=0);
    setProperty("GiuliaDisplayPowerError",error,32);
    setProperty("GiuliaDisplayPowerFrozen",fDisplayPower.frozen!=0);
    IOLog("GIULIA DISPLAY POWER: request=%llu known=%u on=%u sleep=%u error=%d frozen=%u irq=%#x status=%#x ack=%#x requests=%u transitions=%u\n",
        (unsigned long long)requested,fDisplayPower.known,fDisplayPower.on,fDisplayPower.sleeping,
        error,fDisplayPower.frozen,fDisplayPower.interrupts,fDisplayPower.status,
        fDisplayPower.ack,fDisplayPower.requests,fDisplayPower.transitions);
    IOLockUnlock(fDisplayPowerLock);
    return error==GDP_OK?kIOReturnSuccess:error==GDP_BUSY?kIOReturnBusy:kIOReturnIOError;
}
