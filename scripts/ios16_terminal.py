"""Attach bounded terminal queries to the pinned CDC and UFS owners."""
from ios16_sources import kernel_source
from pathlib import Path
import json
import re


def debug_trust_source(manifest):
    data=json.loads(Path(manifest).read_text())
    if data.get('schema')!=1 or data.get('purpose')!='giulia-debug-userland':
        raise ValueError('Expected stage-debug-userland manifest')
    files=data.get('files',{})
    if not {'/usr/local/giulia/giulia-debugd','/usr/local/giulia/bin/sh'} <= files.keys():
        raise ValueError('Debug manifest lacks daemon or shell')
    hashes=set()
    for name, record in files.items():
        if not re.fullmatch(r'/usr/local/giulia/(?:giulia-debugd|(?:bin|lib)/[A-Za-z0-9_.+-]+)',name):
            raise ValueError('Debug trust path outside staged bundle')
        if not re.fullmatch('[0-9a-f]{64}',record.get('sha256','')):
            raise ValueError('Missing binary digest')
        values=record.get('cdhashes',[])
        if not values or any(not re.fullmatch('[0-9a-f]{40}',h) for h in values):
            raise ValueError('Invalid CodeDirectory hash')
        hashes.update(values)
    if not 1<=len(hashes)<=256:raise ValueError('Debug trust list exceeds 256 hashes')
    rows=',\n'.join('{'+','.join('0x'+h[i:i+2] for i in range(0,40,2))+'}' for h in sorted(hashes))
    return ('#include <pexpert/pexpert.h>\n'
            'static bool giulia_debug_trusted(const void *hash, size_t length) {\n'
            '    int enabled=0; PE_parse_boot_argn("giulia_debug",&enabled,sizeof(enabled));\n'
            '    if(enabled!=1 || !hash || length!=20) return false;\n'
            '    static const unsigned char hashes[][20]={'+rows+'};\n'
            '    for(unsigned i=0;i<sizeof(hashes)/sizeof(hashes[0]);i++)\n'
            '        if(!memcmp(hash,hashes[i],20)) return true;\n'
            '    return false;\n}\n')


def gpu_terminal_source(gpu=False):
    if gpu:
        return '#define GIULIA_GPU_INCLUDED 1\nextern int giulia_gpu_terminal(const char *);\n'
    return ('#define GIULIA_GPU_INCLUDED 0\n'
            'static int giulia_gpu_terminal(const char *command) {\n'
            '    if(strcmp(command,"gpu.status") && strcmp(command,"gpu.observe"))return 0;\n'
            '    printf("GIULIA GPU: command=%s service=unavailable stage=not-compiled hardware_ready=0 acceleration=0\\n",command);\n'
            '    return 1;\n}\n')


def keys_terminal_source(gui=False):
    if gui:
        return ('#define GIULIA_KEYS_INCLUDED 1\nextern void giulia_keys_debug(void);\n'
                'extern int giulia_slider_terminal(const char *);\n')
    return ('#define GIULIA_KEYS_INCLUDED 0\n'
            'static void giulia_keys_debug(void) {\n'
            '    printf("GIULIA KEYS: compiled=0 service=unavailable stage=not-compiled\\n");\n}\n'
            'static int giulia_slider_terminal(const char *cmd) {\n'
            '    if(strncmp(cmd,"slider.",7))return 0;\n'
            '    printf("GIULIA SLIDER: compiled=0 service=unavailable\\n");return 1;\n}\n')


def display_terminal_source(gui=False):
    if gui:
        return ('#define GIULIA_DISPLAY_CTRL_INCLUDED 1\n'
                'extern int giulia_display_dpu_status(void);\n'
                'extern int giulia_display_dpu_flip(void);\n'
                'extern int giulia_display_set_brightness_pct(unsigned);\n'
                'extern int giulia_display_set_hz(unsigned);\n')
    return ('#define GIULIA_DISPLAY_CTRL_INCLUDED 0\n'
            'static int giulia_display_dpu_status(void) {\n'
            '    printf("GIULIA DPU: compiled=0 service=unavailable stage=not-compiled\\n");return 0;\n}\n'
            'static int giulia_display_dpu_flip(void) {\n'
            '    printf("GIULIA DPU FLIP: compiled=0 service=unavailable stage=not-compiled\\n");return 0;\n}\n'
            'static int giulia_display_set_brightness_pct(unsigned pct) {\n'
            '    (void)pct;printf("GIULIA DISPLAY: compiled=0 service=unavailable stage=not-compiled\\n");return 0;\n}\n'
            'static int giulia_display_set_hz(unsigned hz) {\n'
            '    (void)hz;printf("GIULIA DISPLAY: compiled=0 service=unavailable stage=not-compiled\\n");return 0;\n}\n')


def audio_terminal_source(audio=False):
    """Embed board metadata queries and read-only QUPv3 I2C4 SIA9177 probe."""
    root = Path(__file__).resolve().parents[1]
    mapping = kernel_source((root/'ios16/audio/giulia_audio_mapping.h').read_text()).replace(
        '#include <stdint.h>\n', '').replace('#include <stddef.h>\n', '')
    sia9177 = kernel_source((root/'ios16/audio/giulia_audio_sia9177.h').read_text()).replace(
        '#include <stdint.h>\n', '').replace('#include <stddef.h>\n', '')
    terminal_inc = kernel_source((root/'ios16/audio/giulia_audio_terminal.inc').read_text()).replace(
        '#ifndef GIULIA_AUDIO_SIA9177_H\n#include "giulia_audio_sia9177.h"\n#endif\n', '')
    runtime = ('extern int giulia_audio_runtime_command(const char *);\n' if audio else
               'static int giulia_audio_runtime_command(const char *cmd) {(void)cmd;return 0;}\n')
    return runtime + mapping + '\n' + sia9177 + '\n' + terminal_inc


def usb_ncm_source():
    """Embed opt-in USB CDC-NCM 1.0 framing engine and DWC3/ifnet runtime."""
    root = Path(__file__).resolve().parents[1]
    ncm_core = kernel_source((root / 'ios16/terminal/giulia_usb_ncm.h').read_text())
    ncm_runtime = kernel_source((root / 'ios16/terminal/giulia_usb_ncm_runtime.inc').read_text()).replace(
        '#ifndef GIULIA_USB_NCM_H\n#include "giulia_usb_ncm.h"\n#endif\n', '')
    return ncm_core + '\n' + ncm_runtime


def terminal_sources(usb: Path, block: Path, edit, wifi=False, gui=False, gpu=False, audio=False, modem=False):
    if 'giulia_terminal_command' in usb.read_text():
        raise ValueError('Terminal integration already applied')
    root = Path(__file__).resolve().parents[1]
    usb_core = kernel_source((root/'ios16/terminal/giulia_terminal_usb.h').read_text()).replace('#include <stdint.h>\n', '')
    abi = kernel_source((root/'ios16/common/giulia_debug_abi.h').read_text()).replace('#include <stdint.h>\n', '')
    shell = kernel_source((root/'ios16/terminal/giulia_shell.inc').read_text()).replace(
        '/* GIULIA_DEBUG_ABI is embedded here by the profile generator. */', abi)
    reboot = kernel_source((root/'ios16/platform/giulia_reboot.inc').read_text()).replace(
        '/* GIULIA_REBOOT_CORE is embedded here by the profile generator. */',
        kernel_source((root/'ios16/platform/giulia_reboot.h').read_text()).replace('#include <stdint.h>\n', ''))
    haptics = kernel_source((root/'ios16/platform/giulia_platform_haptics.inc').read_text()).replace(
        '/* GIULIA_HAPTICS_CORE is embedded here by the profile generator. */',
        kernel_source((root/'ios16/platform/giulia_platform_haptics.h').read_text()).replace('#include <stdint.h>\n', ''))
    bt_fw = (kernel_source((root/'ios16/common/giulia_sha256.h').read_text()) + '\n' +
             kernel_source((root/'ios16/bt/giulia_bt_firmware.h').read_text()).replace(
                 '#ifndef GIULIA_WIFI_SHA256_H\n#include "giulia_sha256.h"\n#endif\n', ''))
    bt = kernel_source((root/'ios16/bt/giulia_bt.inc').read_text()).replace(
        '/* GIULIA_BT_FW_CORE is embedded here by the profile generator. */',
        bt_fw).replace(
        '/* GIULIA_BT_UART_CORE is embedded here by the profile generator. */',
        kernel_source((root/'ios16/bt/giulia_bt_geni_uart.h').read_text())).replace(
        '/* GIULIA_BT_HCI_CORE is embedded here by the profile generator. */',
        kernel_source((root/'ios16/bt/giulia_bt_hci_qca.h').read_text())).replace(
        '/* GIULIA_BT_H4_SHIM_CORE is embedded here by the profile generator. */',
        kernel_source((root/'ios16/bt/giulia_bt_h4_shim.h').read_text()).replace(
            '#ifndef GIULIA_BT_HCI_QCA_H\n#include "giulia_bt_hci_qca.h"\n#endif\n', '')).replace(
        '/* GIULIA_BT_CDEV_CORE is embedded here by the profile generator. */',
        kernel_source((root/'ios16/bt/giulia_bt_cdev.h').read_text()).replace(
            '#ifndef GIULIA_BT_H4_SHIM_H\n#include "giulia_bt_h4_shim.h"\n#endif\n', ''))
    screen = kernel_source((root/'ios16/terminal/giulia_screen.inc').read_text()).replace(
        '/* GIULIA_SCREEN_CORE is embedded here by the profile generator. */',
        kernel_source((root/'ios16/terminal/giulia_screen.h').read_text()).replace('#include <stdint.h>\n','').replace('#include <stddef.h>\n',''))
    screen = screen.replace('/* GIULIA_SCREEN_PROVIDER is embedded here by the profile generator. */',
        'extern int giulia_screen_capture_size(uint8_t *,size_t,unsigned *,unsigned *,unsigned);' if gui else
        'static int giulia_screen_capture_size(uint8_t *p,size_t n,unsigned *w,unsigned *h,unsigned m) '
        '{(void)p;(void)n;(void)w;(void)h;(void)m;return 0;}')
    remote = kernel_source((root/'ios16/terminal/giulia_input.inc').read_text()).replace(
        '/* GIULIA_INPUT_PROVIDER is embedded here by the profile generator. */',
        ('extern unsigned giulia_remote_ready(void);\n'
         'extern int giulia_remote_touch(unsigned,unsigned,unsigned);\n'
         'extern int giulia_remote_hid(unsigned,unsigned,unsigned);') if gui else
        ('static unsigned giulia_remote_ready(void) {return 0;}\n'
         'static int giulia_remote_touch(unsigned d,unsigned x,unsigned y) {(void)d;(void)x;(void)y;return 0;}\n'
         'static int giulia_remote_hid(unsigned p,unsigned u,unsigned d) {(void)p;(void)u;(void)d;return 0;}'))
    screen = screen.replace('/* GIULIA_INPUT_CORE is embedded here by the profile generator. */', remote)
    code = (keys_terminal_source(gui) + display_terminal_source(gui) + gpu_terminal_source(gpu) + 'extern unsigned long gPhysBase, gPhysSize;\n' +
            usb_core + '\n' + shell + '\n' +
            kernel_source((root/'ios16/terminal/giulia_mmio.inc').read_text()) + '\n' +
            reboot + '\n' + haptics + '\n' + bt + '\n' + screen + '\n' + audio_terminal_source(audio) + '\n' +
            kernel_source((root / 'ios16/terminal/giulia_terminal.inc').read_text()))
    if audio:
        code = code.replace('audio=audio.status,audio.map stage=board-mapping-only hardware_ready=0 playback=0 recording=0',
                            'audio=audio.status,audio.map,audio.amp.probe,audio.adsp.status,audio.adsp.start,audio.adsp.stop,audio.adsp.spf,audio.adsp.tone,audio.adsp.chime,audio.adsp.bridge,audio.adsp.bridge_stop,audio.preflight,audio.start,audio.stop,audio.test runtime=1 provider_required=1 hardware_verified=0')
    if modem:
        code='extern int giulia_modem_terminal(const char *);\n'+code
        code=code.replace('    if(gaudio_command(cmd))return 1;',
                          '    if(giulia_modem_terminal(cmd))return 1;\n    if(gaudio_command(cmd))return 1;')
        anchor='        printf("GIULIA TERM: keys=keys.status compiled='
        if code.count(anchor)!=1:raise ValueError('Terminal feature anchor changed')
        code=code.replace(anchor,
                          '        printf("GIULIA TERM: modem=modem.status,modem.start,modem.stop,modem.suspend,modem.resume runtime_abi=1\\n");\n'+anchor)
    if wifi:
        code='extern int giulia_wifi_terminal(const char *);\n'+code
        code=code.replace('    if(gs_command(cmd) || gm_command(cmd) || gr_command(cmd)) return 1;',
                          '    if(giulia_wifi_terminal(cmd) || gs_command(cmd) || gm_command(cmd) || gr_command(cmd)) return 1;')
    edit(usb, '#include "vermeer_usb_protocol.h"',
         '#include "vermeer_usb_protocol.h"\n'
         '#include <kern/locks.h>\n'
         '#include <sys/kern_event.h>\n'
         '#include <sys/sockio.h>\n'
         '#include <sys/kpi_mbuf.h>\n'
         '#include <net/if.h>\n'
         '#include <net/if_var.h>\n'
         '#include <net/if_dl.h>\n'
         '#include <net/if_media.h>\n'
         '#include <net/if_types.h>\n'
         '#include <net/kpi_interface.h>\n'
         '#include <net/if_ether.h>')
    edit(usb, 'static void stop_data(void)\n{\n    for (unsigned ep=2;ep<6;ep++) {',
         usb_ncm_source() + '\nstatic void stop_data(void)\n{\n    gncm_stop_all();\n    for (unsigned ep=2;ep<6;ep++) {')
    edit(usb, '    wr(DALEPENA,3|(1u<<2)|(1u<<3)|(1u<<5));',
         '    wr(DALEPENA,3|(1u<<2)|(1u<<3)|(1u<<5)|gncm_configure(u.mps));')
    edit(usb, '    if (u.setups++<40) printf("VERMEER USB: setup %02x %02x %04x %04x len%u\\n",s[0],s[1],value,index,length);\n    switch (kind) {',
         '    if (u.setups++<40) printf("VERMEER USB: setup %02x %02x %04x %04x len%u\\n",s[0],s[1],value,index,length);\n'
         '    if (gncm_handle_setup(s,data)) return;\n    switch (kind) {')
    edit(usb, '    unsigned ep=(e>>1)&31,type=(e>>6)&15,status=(e>>12)&15;\n    if (type==1) {',
         '    unsigned ep=(e>>1)&31,type=(e>>6)&15,status=(e>>12)&15;\n'
         '    if (gncm_handle_ep_event(ep,type,status)) return;\n    if (type==1) {')
    edit(usb, '        case DATA_PHASE:\n            if (u.set_line) {',
         '        case DATA_PHASE:\n            if (gncm_ep0_out_complete(ep,(unsigned)n)) break;\n            if (u.set_line) {')
    edit(usb, '    vm_offset_t qs=ml_io_map(0xa6f8800,0x100);\n    if (!qs) return;',
         '    gncm_init_dma(width);\n    vm_offset_t qs=ml_io_map(0xa6f8800,0x100);\n    if (!qs) return;')
    edit(usb, 'static void command_line(void)', code + '\nstatic void command_line(void)')
    # Keep ping/sample/status adjacent: the complete-boot-log patch uses them
    # as context when it extends the status response later in the GUI profile.
    edit(usb, '    else if (!strcmp(u.command,"ping"))',
         '    else if (giulia_usb_ncm_command(u.command)) {}\n'
         '    else if (giulia_terminal_command(u.command)) {}\n'
         '    else if (!strcmp(u.command,"ping"))')
    edit(usb, 'commands help status ping replay',
         'commands help status ping replay info uptime memory ps bootargs display usb ufs features shell shell.size reg.* reboot.fastboot reboot.status haptics.status haptics.buzz bt.status bt.probe bt.start bt.info bt.scan bt.ext_scan bt.inquiry bt.shim_test bt.cdev.enable bt.cdev.status bt.cdev.disable bt.stop screen.start screen.stop screen.snapshot screen.configure input.status input.touch input.key input.button input.release input.keepalive gpu.status gpu.observe audio.status audio.map'
         + ' keys.status power.status battery.status idle.status idle.ret.probe power.profile.eco power.profile.balanced power.profile.perf slider.status slider.calibrate slider.hid slider.stop display.dpu.status display.brightness display.hz display.dpu.flip usb.ncm.status usb.ncm.txtest usb.ncm.ping usb.ncm.ipv4'
         + (' audio.adsp.status audio.adsp.start audio.adsp.stop audio.adsp.spf audio.adsp.tone audio.adsp.chime audio.adsp.bridge audio.adsp.bridge_stop audio.preflight audio.start audio.stop audio.test' if audio else ''))
    if modem:
        edit(usb, 'audio.status audio.map',
             'audio.status audio.map modem.status modem.start modem.stop modem.suspend modem.resume modem.mpss.status modem.mpss.start modem.mpss.stop')
    edit(usb, '; queries only', '; shell/MMIO require development boot args')
    edit(usb, '(read only)', '(development protocol 2)')
    edit(usb, 'RAM log and read-only commands', 'RAM log and protocol 2 terminal')
    edit(usb, 'USB can read the RAM console ring and issue four bounded queries only.',
         'USB exposes log queries plus opt-in root PTY and explicit MMIO access.')
    edit(usb, '    sync_dma(RX,RX_SIZE);u.rx_bytes+=length;',
         '    sync_dma(RX,RX_SIZE);u.rx_bytes+=length;\n'
         '    if (gs_receive((const uint8_t *)(u.dma+RX),length)) { receive_arm(); return; }')
    edit(usb, '    unsigned n=vermeer_debug_copy(&u.cursor,(char *)(u.dma+TX),TX_SIZE);',
         '    unsigned screen_n=0;\n'
         '    if (gscreen_transmit((uint8_t *)(u.dma+TX),TX_SIZE-1,&screen_n)) {\n'
         '        if(screen_n) { transfer(3,TX,screen_n,T_NORMAL);u.tx_bytes+=screen_n; }\n'
         '        return;\n    }\n'
         '    unsigned shell_n=0;\n'
         '    if (gs_transmit((char *)(u.dma+TX),TX_SIZE-1,u.mps,&shell_n)) {\n'
         '        if(shell_n) { transfer(3,TX,shell_n,T_NORMAL);u.tx_bytes+=shell_n; }\n'
         '        return;\n    }\n'
         '    unsigned n=vermeer_debug_copy(&u.cursor,(char *)(u.dma+TX),TX_SIZE);')
    edit(usb, '    while (!u.failed) {', '    gncm_start_net_thread();\n    gs_register();\n    while (!u.failed) {')
    edit(usb, '        transmit();',
         '        ginput_tick(gscreen_now());\n'
         '        if (!u.configured || !u.dtr) {gs_disconnect();gscreen_disconnect();}\n'
         '        if (gncm_poll()) count=1;\n        transmit();')
    edit(usb, '    wr(DEVTEN,0);wr(DCTL,rd(DCTL)&~RUN);\n    thread_terminate(current_thread());',
         '    gs_disconnect();gscreen_disconnect();gncm_shutdown();\n    wr(DEVTEN,0);wr(DCTL,rd(DCTL)&~RUN);\n    thread_terminate(current_thread());')
    code = kernel_source((root / 'ios16/storage/giulia_terminal_ufs.inc').read_text())
    edit(block, 'static uint64_t vb_device_bytes(void)', code + '\nstatic uint64_t vb_device_bytes(void)')
