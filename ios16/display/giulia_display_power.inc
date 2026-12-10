/* Included after AppleCLCD. Only iOS display-power requests call this path. */
#include "../common/giulia_input_provider.h"
extern "C" vm_offset_t ml_io_map(vm_offset_t,vm_size_t);
static volatile unsigned giulia_panel_off_flag;
static void (*giulia_panel_wake_cb)(void);
extern "C" int giulia_display_is_off(void)
{return __atomic_load_n(&giulia_panel_off_flag,__ATOMIC_ACQUIRE)!=0u;}
extern "C" void giulia_display_register_wake(void (*callback)(void))
{__atomic_store_n(&giulia_panel_wake_cb,callback,__ATOMIC_RELEASE);}
static uint32_t giulia_panel_read(void *context,unsigned offset)
{
    vm_offset_t base=(vm_offset_t)context;
    uint32_t value=*(volatile uint32_t *)(base+offset);
    __asm__ volatile("dsb sy" ::: "memory");return value;
}
static void giulia_panel_write(void *context,unsigned offset,uint32_t value)
{
    vm_offset_t base=(vm_offset_t)context;
    *(volatile uint32_t *)(base+offset)=value;
    __asm__ volatile("dsb sy" ::: "memory");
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
    if(!error && requested) {
        wakeVsyncFast();
        void (*cb)(void)=__atomic_load_n(&giulia_panel_wake_cb,__ATOMIC_ACQUIRE);
        if(cb)cb();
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
