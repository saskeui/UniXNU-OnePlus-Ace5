/* Included in the CDC translation unit after its transport definitions.
 * Bounded queries and explicit development shell/MMIO/Fastboot commands.
 */
#include <sys/proc.h>
#include <sys/proc_internal.h>
/* vm_page.h is private to the Mach build and is not exported to BSD sources.
 * Match the unsigned counters defined in Darwin 22 vm_resident.c, as vm_unix.c
 * does for its read-only page-count sysctls. */
extern unsigned int vm_page_free_count,vm_page_active_count;
extern unsigned int vm_page_inactive_count,vm_page_wire_count;

/* version[] is already declared by sys/systm.h as a writable char array. */
extern unsigned long gPhysBase, gPhysSize;
extern void giulia_ufs_debug(void);
extern void giulia_power_status(void);
extern int giulia_power_terminal(const char *cmd);
extern void giulia_battery_status(void);
extern void giulia_idle_status(void);
extern int giulia_idle_terminal(const char *cmd);
extern void giulia_usb_ncm_status(void);
#ifndef GIULIA_PLATFORM_INCLUDED
#define GIULIA_PLATFORM_INCLUDED 0
#endif
#if GIULIA_PLATFORM_INCLUDED
extern int giulia_platform_terminal(const char *cmd);
#else
static int giulia_platform_terminal(const char *cmd)
{
    if(!strcmp(cmd,"platform.pas.probe") || !strcmp(cmd,"platform.smem.status") ||
       !strcmp(cmd,"platform.media.status") || !strcmp(cmd,"platform.nfc.probe") ||
       !strcmp(cmd,"platform.vpu.probe") || !strcmp(cmd,"platform.vpu.status") ||
       !strcmp(cmd,"platform.vpu.pas") || !strcmp(cmd,"platform.vpu.start") ||
       !strcmp(cmd,"platform.vpu.h264") || !strcmp(cmd,"platform.vpu.h264_decode") ||
       !strcmp(cmd,"platform.vpu.hevc_decode") ||
       !strcmp(cmd,"platform.cam.probe") || !strcmp(cmd,"platform.cam.status") ||
       !strcmp(cmd,"platform.cam.pas") || !strcmp(cmd,"platform.cam.hfi") ||
       !strcmp(cmd,"platform.cam.cci_probe") || !strcmp(cmd,"platform.cam.sensors") ||
       !strcmp(cmd,"platform.cam.sensor_probe")) {
        printf("GIULIA PLATFORM: command=%s compiled=0 service=unavailable stage=not-compiled writes=0\n",cmd);
        return 1;
    }
    if(!strncmp(cmd,"platform.",9)) {
        printf("GIULIA PLATFORM: rejected=invalid-command commands=platform.pas.probe,platform.smem.status,platform.media.status,platform.nfc.probe,platform.vpu.probe,platform.vpu.status,platform.vpu.pas,platform.vpu.start,platform.vpu.h264,platform.vpu.h264_decode,platform.vpu.hevc_decode,platform.cam.probe,platform.cam.status,platform.cam.pas,platform.cam.hfi,platform.cam.cci_probe,platform.cam.sensors,platform.cam.sensor_probe writes=0\n");
        return 1;
    }
    return 0;
}
#endif

static int giulia_terminal_proc(proc_t p, void *arg)
{
    unsigned *count = arg;
    char name[64] = {0};
    proc_name(proc_pid(p), name, sizeof(name));
    printf("GIULIA TERM: pid=%d name=%s\n", proc_pid(p), name);
    return ++*count >= 128 ? PROC_RETURNED_DONE : PROC_RETURNED;
}

static int giulia_terminal_command(const char *cmd)
{
    if(!strcmp(cmd,"keys.status")) {giulia_keys_debug();return 1;}
    if(!strcmp(cmd,"power.status")) {giulia_power_status();return 1;}
    if(giulia_power_terminal(cmd))return 1;
    if(!strcmp(cmd,"battery.status")) {giulia_battery_status();return 1;}
    if(giulia_idle_terminal(cmd))return 1;
    if(!strcmp(cmd,"usb.ncm.status")) {giulia_usb_ncm_status();return 1;}
    if(giulia_platform_terminal(cmd))return 1;
    if(!strcmp(cmd,"display.dpu.status")) {(void)giulia_display_dpu_status();return 1;}
    if(!strcmp(cmd,"display.dpu.flip")) {(void)giulia_display_dpu_flip();return 1;}
    if(!strncmp(cmd,"display.brightness ",19)) {
        const char *p=cmd+19;unsigned pct=0;
        if(!ginput_uint(&p,100,&pct) || !ginput_end(p)) {
            printf("GIULIA DISPLAY: rejected=invalid-brightness range=0..100\n");return 1;
        }
        (void)giulia_display_set_brightness_pct(pct);return 1;
    }
    if(!strncmp(cmd,"display.hz ",11)) {
        int hz_opt=0;PE_parse_boot_argn("giulia_display_hz",&hz_opt,sizeof(hz_opt));
        if(!gs_enabled() && hz_opt!=1) {
            printf("GIULIA DISPLAY: hz disabled; requires giulia_debug=1 or giulia_display_hz=1\n");return 1;
        }
        const char *p=cmd+11;unsigned hz=0;
        if(!ginput_uint(&p,120,&hz) || (hz!=60u && hz!=120u) || !ginput_end(p)) {
            printf("GIULIA DISPLAY: rejected=invalid-hz allowed=60,120\n");return 1;
        }
        (void)giulia_display_set_hz(hz);return 1;
    }
    if(!strncmp(cmd,"display.",8)) {
        printf("GIULIA DISPLAY: rejected=invalid-command commands=display.dpu.status,display.dpu.flip,display.brightness,display.hz\n");return 1;
    }
    if(giulia_slider_terminal(cmd))return 1;
    if(gaudio_command(cmd))return 1;
    if(giulia_gpu_terminal(cmd))return 1;
    if(gscreen_command(cmd))return 1;
    if(ghap_command(cmd))return 1;
    if(gbt_command(cmd))return 1;
    if(gs_command(cmd) || gm_command(cmd) || gr_command(cmd)) return 1;
    if (!strcmp(cmd,"info")) {
        printf("GIULIA TERM: protocol=2 board=OnePlus-Ace-5 soc=SM8650\n%s\n",version);
    } else if (!strcmp(cmd,"uptime")) {
        uint64_t ns=0;
        absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
        printf("GIULIA TERM: uptime_ms=%llu\n",ns/1000000);
    } else if (!strcmp(cmd,"memory")) {
        printf("GIULIA TERM: boot_ram_base=%#lx boot_ram_bytes=%lu page_bytes=%lu free_pages=%u active_pages=%u inactive_pages=%u wired_pages=%u (approximate counters)\n",
            gPhysBase,gPhysSize,(unsigned long)PAGE_SIZE,vm_page_free_count,
            vm_page_active_count,vm_page_inactive_count,vm_page_wire_count);
    } else if (!strcmp(cmd,"ps")) {
        unsigned count=0;
        proc_iterate(PROC_ALLPROCLIST,giulia_terminal_proc,&count,NULL,NULL);
        printf("GIULIA TERM: processes=%u limit=128 truncated=%u\n",count,count==128);
    } else if (!strcmp(cmd,"bootargs")) {
        const char *names[]={"cpus","serial","vermeer_usb","giulia_touch","giulia_touch_gpio",
            "giulia_keys","giulia_haptics","giulia_bt","giulia_gpu","giulia_wifip","giulia_ufs_probe","vermeer_ufs_highdma",
            "giulia_cpufreq","giulia_cpufreq_max_mhz","giulia_core_idle","giulia_battery_spmi","giulia_battery_vbus","giulia_usb_ncm","giulia_display_sleep","giulia_backlight","giulia_display_hz","giulia_dpu_zerocopy","giulia_media_probe","giulia_audio","giulia_audio_adsp","giulia_audio_probe"};
        for (unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++) {
            int value=0;
            int present=PE_parse_boot_argn(names[i],&value,sizeof(value));
            printf("GIULIA TERM: bootarg=%s present=%d value=%d\n",names[i],present,value);
        }
    } else if (!strcmp(cmd,"display")) {
        printf("GIULIA TERM: boot_framebuffer width=%lu height=%lu rowbytes=%lu depth=%lu (boot geometry; not live scanout health)\n",
            (unsigned long)PE_state.video.v_width,(unsigned long)PE_state.video.v_height,
            (unsigned long)PE_state.video.v_rowBytes,(unsigned long)PE_state.video.v_depth);
    } else if (!strcmp(cmd,"usb")) {
        printf("GIULIA TERM: usb configured=%u dtr=%u failed=%u events=%u setups=%u mps=%u tx=%llu rx=%llu cursor=%llu log=%llu dropped=%llu tx_buf=%u rx_buf=%u\n",
            u.configured,u.dtr,u.failed,u.events,u.setups,u.mps,u.tx_bytes,u.rx_bytes,
            u.cursor,vermeer_debug_total(),vermeer_debug_dropped(),TX_SIZE,RX_SIZE);
    } else if (!strcmp(cmd,"ufs")) {
        giulia_ufs_debug();
    } else if (!strcmp(cmd,"features")) {
        printf("GIULIA TERM: commands=help,ping,status,replay,info,uptime,memory,ps,bootargs,display,usb,ufs,features,sample\n");
        printf("GIULIA TERM: protocol=2 shell=PTY-daemon giulia_debug=%d reg=map/read/write/rmw/dump/unmap (requires giulia_mmio=1)\n",gs_enabled());
        printf("GIULIA TERM: reboot=reboot.fastboot,reboot.status (requires giulia_debug=1; sync before reset)\n");
        printf("GIULIA TERM: haptics=haptics.status,haptics.buzz pmic=PM8550B spmi=0x0c42d000 sid=7 probe=read-only buzz_requires=giulia_debug=1+giulia_haptics=1\n");
        printf("GIULIA TERM: bt=bt.status,bt.probe,bt.start,bt.info,bt.scan,bt.ext_scan,bt.inquiry,bt.shim_test,bt.cdev.enable,bt.cdev.status,bt.cdev.disable,bt.stop chip=WCN7850 geni=0x00898000 spi=461 gpio=16,17,18,24..27 status=read-only probe_requires=giulia_debug=1+giulia_bt=1 start_scan_requires=giulia_debug=1+giulia_bt=2 cdev=/dev/cu.bluetooth\n");
        printf("GIULIA TERM: screen=screen.start,screen.stop,screen.snapshot,screen.configure GSC1 RGB565_LE max_size=160..2780 max_fps=1..30 default=695,1\n");
        printf("GIULIA TERM: input=input.status,input.touch,input.key,input.button,input.release,input.keepalive coordinates=0..65535 lease_ms=3000\n");
        printf("GIULIA TERM: gpu=gpu.status,gpu.observe compiled=%u observation=explicit-read-only hardware_ready=0\n",GIULIA_GPU_INCLUDED);
        printf("GIULIA TERM: keys=keys.status compiled=%u observation=cached-no-MMIO\n",GIULIA_KEYS_INCLUDED);
        printf("GIULIA TERM: slider=slider.status,slider.calibrate,slider.hid,slider.stop compiled=%u requires=giulia_slider1+gh3 default_hid=0\n",GIULIA_KEYS_INCLUDED);
        printf("GIULIA TERM: audio=audio.status,audio.map stage=board-mapping-only hardware_ready=0 playback=0 recording=0\n");
        printf("GIULIA TERM: power=power.status,power.profile.eco,power.profile.balanced,power.profile.perf,battery.status,idle.status cpufreq=0..3(epss+governor) profile=eco|balanced|perf core_idle=0..2(psci-ro+prime-gate) battery=IOPMPowerSource(spmi-ro) thermal=tsens-v2\n");
        printf("GIULIA TERM: platform=platform.pas.probe,platform.smem.status,platform.media.status,platform.nfc.probe,platform.vpu.probe,platform.vpu.status,platform.vpu.pas,platform.vpu.start,platform.vpu.h264,platform.vpu.h264_decode,platform.vpu.hevc_decode,platform.cam.probe,platform.cam.status,platform.cam.pas,platform.cam.hfi,platform.cam.cci_probe,platform.cam.sensors,platform.cam.sensor_probe compiled=%u probe=read-only smem=0x81d00000 ipcc=0x00406000 media_opt_in=giulia_debug=1+giulia_media_probe=1\n",GIULIA_PLATFORM_INCLUDED);
        printf("GIULIA TERM: display=display.dpu.status,display.dpu.flip,display.brightness,display.hz compiled=%u dpu=read-only-clock-gated zerocopy=opt-in(giulia_dpu_zerocopy=1) backlight=AA577-0x51 hz_opt_in=60,120\n",GIULIA_DISPLAY_CTRL_INCLUDED);
    } else return 0;
    printf("GIULIA TERM: end %s\n",cmd);
    return 1;
}
