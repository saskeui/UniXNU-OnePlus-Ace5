"""Compile the actual AppleCLCD callback with lock/IOKit stubs."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[1]
source=(root/'ios16/display/giulia_display_power.inc').read_text()
callback=source.replace('__asm__ volatile("dsb sy" ::: "memory");','')
stubs=r'''
#include <cassert>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include "giulia_display_power.h"
using vm_offset_t=uintptr_t;
using vm_size_t=size_t;
using IOReturn=int;
enum {kIOReturnSuccess=0,kIOReturnNotReady=1,kIOReturnBusy=2,kIOReturnIOError=3};
struct IOLock { bool held=false;unsigned entries=0; };
static void IOLockLock(IOLock *l){assert(l && !l->held);l->held=true;l->entries++;}
static void IOLockUnlock(IOLock *l){assert(l && l->held);l->held=false;}
static unsigned map_count,commands,last_on,last_sleep,fast_wakes,touch_wakes,cpufreq_wakes;
static int map_available=1,native_error,native_known=1;
extern "C" vm_offset_t ml_io_map(vm_offset_t address,vm_size_t bytes) {
 assert(address==0xae94000 && bytes==0x4000);map_count++;return map_available?0x1000:0;
}
static void IODelay(unsigned) {}
static void IOSleep(unsigned) {}
static void on_touch_wake(void) { touch_wakes++; }
static void on_cpufreq_wake(void) { cpufreq_wakes++; }
static IOLock power_lock,capture_lock,frame_lock;
static int native_power_mode(const struct gdp_io *,struct gdp_state *s,unsigned on,unsigned deep) {
 assert(power_lock.held && capture_lock.held && !frame_lock.held);
 commands++;last_on=on;last_sleep=deep;s->known=native_known;s->on=on;s->sleeping=deep&&!on;s->error=native_error;
 return native_error;
}
#define gdp_power_mode native_power_mode
#define IOLog std::printf
struct AppleCLCD {
 IOLock *fDisplayPowerLock=&power_lock,*fCaptureLock=&capture_lock,*fLock=&frame_lock;
 vm_offset_t fDisplayRegisters=0;gdp_state fDisplayPower={};
 unsigned fDisplaySleepMode=0;
 bool fDisplayPowerOff=false,fDarkStandby=false,fDirty=false;
 void setProperty(const char *,uint64_t,unsigned=0) {}
 void wakeVsyncFast() { fast_wakes++; }
 IOReturn setDisplayPower(uint64_t requested);
};
'''
checks=r'''
int main() {
 AppleCLCD fb;
 giulia_display_register_wake(on_touch_wake);
 giulia_display_register_wake(on_cpufreq_wake);
 giulia_display_register_wake(on_touch_wake); /* idempotent duplicate ignored */
 giulia_display_register_wake(NULL);          /* NULL never clobbers listeners */
 assert(!giulia_display_is_off());
 assert(fb.setDisplayPower(0)==kIOReturnSuccess && fb.fDisplayPowerOff && fb.fDarkStandby && !fb.fDirty);
 assert(giulia_display_is_off() && fast_wakes==0 && touch_wakes==0 && cpufreq_wakes==0);
 assert(commands==1 && !last_on && !last_sleep && map_count==1);
 fb.fDisplaySleepMode=1;
 assert(fb.setDisplayPower(2)==kIOReturnSuccess && !fb.fDisplayPowerOff && !fb.fDarkStandby && fb.fDirty);
 assert(!giulia_display_is_off() && fast_wakes==1 && touch_wakes==1 && cpufreq_wakes==1 && last_sleep==1);
 giulia_display_unregister_wake(on_touch_wake);
 assert(fb.setDisplayPower(0)==kIOReturnSuccess && fb.fDisplayPowerOff);
 assert(fb.setDisplayPower(1)==kIOReturnSuccess && !fb.fDisplayPowerOff);
 assert(touch_wakes==1 && cpufreq_wakes==2);
 assert(commands==4 && last_on==1 && map_count==1);
 native_error=GDP_BUSY;native_known=0;
 assert(fb.setDisplayPower(0)==kIOReturnBusy && !fb.fDisplayPowerOff);
 native_error=GDP_ACK;
 assert(fb.setDisplayPower(1)==kIOReturnIOError);
 assert(!power_lock.held && !capture_lock.held && !frame_lock.held);
 fb.fDisplayRegisters=0;map_available=0;unsigned count=commands;
 assert(fb.setDisplayPower(0)==kIOReturnIOError && commands==count);
 fb.fDisplayPowerLock=nullptr;
 assert(fb.setDisplayPower(0)==kIOReturnNotReady && commands==count);
 assert(!power_lock.held && !capture_lock.held && !frame_lock.held);
 puts("AppleCLCD power callback: actual C++ passes 0-off/nonzero-on, serialization, redraw, map failure and truthful error tests");
}
'''
with tempfile.TemporaryDirectory() as folder:
    test=Path(folder)/'callback.cpp'
    binary=Path(folder)/'callback'
    test.write_text(stubs+callback+checks)
    subprocess.run(['clang++','-std=c++14','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    '-I'+str(root/'ios16/display'),str(test),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
