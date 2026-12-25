"""CMD USB terminal: bounded commands, raw capture, and diagnostic bundles."""
import argparse
import codecs
from collections import deque
from contextlib import contextmanager
from datetime import datetime
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
sys.path.insert(0, str(Path(__file__).resolve().parent))
from ios16_screen import ScreenWire, ScreenStore, ScreenViewer, ScreenControl

DEVICE_COMMANDS = ('help', 'ping', 'status', 'replay', 'sample', 'features',
                   'info', 'uptime', 'memory', 'ps', 'bootargs', 'display', 'usb', 'ufs', 'shell',
                   'wifi.start','wifi.status','wifi.link','wifi.leave','wifi.scan','wifi.scan_passive','wifi.scan_5g_hdr_only','wifi.scan_5g_cap500','wifi.scan_5g_all','wifi.scan_dual','wifi.bss','reboot.fastboot','reboot.status',
                   'haptics.status',
                   'bt.status','bt.probe','bt.start','bt.info','bt.scan','bt.ext_scan','bt.inquiry','bt.shim_test','bt.cdev.enable','bt.cdev.status','bt.cdev.disable','bt.stop',
                   'gpu.status','gpu.observe',
                   'keys.status','power.status','power.profile.eco','power.profile.balanced','power.profile.perf','battery.status','idle.status','idle.ret.probe',
                   'platform.pas.probe','platform.smem.status','platform.media.status','platform.nfc.probe','platform.vpu.probe','platform.vpu.status','platform.vpu.pas','platform.vpu.start','platform.vpu.h264','platform.vpu.h264_decode','platform.vpu.hevc_decode','platform.cam.probe','platform.cam.status','platform.cam.pas','platform.cam.hfi','platform.cam.cci_probe','platform.cam.sensors','platform.cam.sensor_probe',
                   'display.dpu.status','display.dpu.flip',
                   'slider.status','slider.stop',
                   'audio.status','audio.map','audio.amp.probe','audio.adsp.status','audio.adsp.start','audio.adsp.stop','audio.adsp.spf','audio.adsp.tone','audio.adsp.chime','audio.adsp.bridge','audio.adsp.bridge_stop','audio.adsp.sensors','audio.preflight','audio.start','audio.stop','audio.test',
                   'modem.status','modem.start','modem.stop','modem.suspend','modem.resume','modem.mpss.status','modem.mpss.start','modem.mpss.stop',
                   'gpu.hfi.pin','gpu.hfi.status','gpu.hfi.query','gpu.hfi.poll','gpu.hfi.log',
                   'gpu.gmu.load','gpu.gmu.start','gpu.gmu.status','gpu.gmu.probe','gpu.a750.start','gpu.a750.ring','gpu.a750.ib1','gpu.a750.online','gpu.a750.offline','gpu.a750.uabi_smoke','gpu.a750.blit','gpu.a750.compute','gpu.a750.draw3d','gpu.a750.tex','gpu.a750.present','gpu.a750.present.clear','gpu.a750.uc_smoke','gpu.a750.uc_compute','gpu.cmddb','gpu.stack','gpu.share',
                   'usb.ncm.status','usb.ncm.txtest','usb.ncm.ping','usb.ncm.ipv4','usb.ncm.renotify',
                   'screen.start','screen.stop','screen.snapshot',
                   'input.status','input.release','input.keepalive')
TOPICS = {
    'wifi': r'WIFI|PCIE|GIULIA PCI:|GIULIA SMMU:|WCN|MHI|QMI|QMP|PMU|WMI|IO80211',
    'gpu': r'GPU|GMU|ADRENO|SMMU',
    'audio': r'GIULIA AUDIO:|LPASS|ADSP|SoundWire|WCD93|SIA91|WSA88',
    'modem': r'GIULIA MODEM:|GIULIA PLATFORM:|MPSS|CommCenter|RMTFS|RMNET|\bIPA\b',
    'touch': r'TOUCH|HID|TouchCom',
    'display': r'FB:|framebuffer|display|scanout|backboard|GIULIA DPU:|GIULIA BACKLIGHT:|GIULIA DISPLAY',
    'ufs': r'UFS|BLOCK:|ROOT:|HFS|I/O error',
    'usb': r'USB|DEBUG:|TERM:.*usb|GIULIA NCM:',
    'process': r'SMP |pid=|launchd|SpringBoard|backboard',
    'panic': r'panic|fault|exception|crash|abort',
    'power': r'GIULIA POWER:|GIULIA CPUFREQ:|GIULIA BATTERY:|GIULIA IDLE:|TSENS|power|clock|GDSC|regulator|PMIC|battery',
    'haptics': r'GIULIA HAPTICS:|HV-Haptics|HAP525|PM8550B',
    'bt': r'GIULIA BT:|WCN7850|BT_KIWI|GENI.*898000|\bHCI\b|\bEDL\b',
    'platform': r'GIULIA PLATFORM:|GIULIA MEDIA:|GIULIA NFC:|GIULIA VPU:|GIULIA IRIS VPU:|GIULIA CAM:|SMEM|SMP2P|IPCC|PAS_IS_SUPPORTED',
    'all': r'.',
}
HELP = '''Device commands (new kernel needed except help/ping/status/replay/sample):
  info uptime memory ps bootargs display usb ufs features
  help / ping / status / replay / sample (GUI sampler)
  wifi.status / wifi.start   inspect/release an opted-in pre-DMA wait
  wifi.link / wifi.leave     inspect link/RSN/DP state or queue disconnect (giulia_debug=1)
  wifi.join <ssid> [pass]    opt-in WCN7850 open/WPA2/WPA3 association (giulia_debug=1; passphrase redacted)
  wifi.scan / wifi.scan_passive / wifi.scan_5g_hdr_only / wifi.scan_5g_cap500 / wifi.scan_5g_all / wifi.scan_dual / wifi.bss  opt-in WCN7850 live OTA scan & cached BSS dump (giulia_debug=1)
  gpu.status              retained GPU preparation/last-observation state
  gpu.observe             queue gated read-only power/SMMU observation
  gpu.hfi.pin             retain diagnostic DMA buffers until reboot (mode 3)
  gpu.hfi.status          inspect the 17 HWSCHED queue headers
  gpu.hfi.query           enqueue warmboot query; manual doorbell still required
  gpu.hfi.poll            drain bounded HFI reply/debug packets
  gpu.hfi.log             read the first 64 words of the GMU log buffer
  gpu.cmddb               read-only cmd-db (0x81c60000) ARC/BCM & HFI table audit
  gpu.gmu.probe           read-only GMU/GPUCC/SMMU pre-TCM status probe (mode 3)
  gpu.a750.start          opt-in Adreno 750v2 G3 GMU+SMMU+3-queue HFI+GX start (giulia_debug=1, mode 3)
  gpu.a750.ring           opt-in Adreno 750v2 G4 CP/SQE/ZAP + RB0 CP_MEM_WRITE fence proof (after gpu.a750.start)
  gpu.a750.ib1            opt-in Adreno 750v2 G5A CP_INDIRECT_BUFFER IB1 + scratch BO proof (after gpu.a750.start)
  gpu.a750.online         opt-in Adreno 750v2 G5B persistent live RB0+CB0 bring-up for GiuliaGPUUserClient (giulia_debug=1)
  gpu.a750.offline        opt-in Adreno 750v2 G5B clean CP halt + CB0 restore teardown (giulia_debug=1)
  gpu.a750.uabi_smoke     opt-in Adreno 750v2 G5B UABI BO + IB1 fence smoke test (giulia_debug=1)
  gpu.a750.blit           opt-in Adreno 750v2 G5C hardware 2D solid fill + texture copy verification (giulia_debug=1)
  gpu.a750.compute        opt-in Adreno 750v2 G6 programmable SP ir3 compute shader verification (giulia_debug=1)
  gpu.a750.draw3d         opt-in Adreno 750v2 G7 hardware 3D flat + Gouraud RGB triangle verification (giulia_debug=1)
  usb.ncm.status          USB CDC-NCM en1 480 Mbps Ethernet link/ring/counter status (giulia_usb_ncm=1)
  audio.status           audio stage + read-only SIA9177 I2C4 GCC/TLMM pinmux probe (writes=0)
  audio.map              firmware/source board metadata; does not map MMIO
  audio.amp.probe        opt-in QUPv3 I2C4 Dual SIA9177 0x6c/0x6d Chip-ID probe (giulia_debug=1 giulia_audio_probe=1)
  audio.adsp.status      read-only SM8650 ADSP PAS 36+1 carveout/SMEM/pack status (writes=0)
  audio.adsp.start       opt-in SM8650 ADSP PAS 36+1 bring-up (giulia_audio=1 giulia_debug=1 giulia_audio_adsp=1)
  audio.adsp.stop        opt-in SM8650 ADSP PAS 1+36 clean shutdown (giulia_audio=1 giulia_debug=1 giulia_audio_adsp=1)
  audio.adsp.spf         opt-in live GLINK adsp_apps + GPR APM_CMD_GET_SPF_STATE handshake (after audio.adsp.start)
  audio.adsp.tone        opt-in bounded 1.5s -24 dBFS 440 Hz speaker tone + unconditional SIA9177 mute (after audio.adsp.start)
  audio.adsp.chime       opt-in bounded 1.8s -12 dBFS C5->E5->G5 L/R/Stereo chime + SIA9177 readout (after audio.adsp.start)
  audio.adsp.bridge      opt-in persistent ADSP/SMMU/SIA9177 SPSC ring consumer for GiuliaAudioUserClient (after audio.adsp.start)
  audio.adsp.bridge_stop stop persistent ADSP bridge and unconditionally mute SIA9177 amps
  audio.adsp.sensors     opt-in read-only ADSP GLINK IPCRTR QRTR & SSC (0x190) accel/gyro/ALS probe (after audio.adsp.start; zero LUN 5)
  audio.preflight        opted-in runtime firmware/provider status
  audio.start / audio.stop   require native platform lease (not yet supplied)
  audio.test             bounded speaker test; also requires calibrated PCM provider
  modem.status           one lifecycle/subscription/bearer snapshot with epoch
  modem.start / modem.stop   submit through the unified resource/lifecycle controller
  modem.suspend / modem.resume   coordinated storage/DMA and remote state transition
  reboot.fastboot         sync disks and restart into Fastboot (debug kernel)
  reboot.status           inspect a pending reboot request
  haptics.status          read-only PM8550B SPMI v7 HV-Haptics probe (no writes)
  haptics.buzz MS [MV]    opt-in direct-play buzz (10..500 ms, 500..3500 mV; requires giulia_debug=1 giulia_haptics=1)
  bt.status               read-only WCN7850 GPIO 16..18/24..27 + GCC + GENI 0x00898000 + __BT_FW probe (no writes)
  bt.probe                opt-in WCN7850 H4 HCI/EDL probe (115200/3.2 Mbps; requires giulia_debug=1 giulia_bt>=1)
  bt.start                opt-in WCN7850 3.2 Mbps __BT_FW rampatch+NVM boot & HCI resync (requires giulia_debug=1 giulia_bt>=2)
  bt.info                 opt-in live HCI version/BD_ADDR/LE 5.4 feature & IBS wake query after bt.start (giulia_debug=1 giulia_bt>=2)
  bt.scan                 opt-in 2s passive BLE scan after bt.start (zero RF TX; requires giulia_debug=1 giulia_bt>=2)
  bt.ext_scan             opt-in 2s BLE 5.4 Extended Advertising passive scan (1M+Coded; requires giulia_debug=1 giulia_bt>=2)
  bt.inquiry              opt-in Classic BR/EDR Mode-2 EIR inquiry (requires giulia_debug=1 giulia_bt>=2)
  bt.shim_test            opt-in 9-step iOS 16 bluetoothd Broadcom->WCN7850 H4 shim live selftest (giulia_debug=1 giulia_bt>=2)
  bt.cdev.enable          opt-in /dev/cu.bluetooth exclusive H4 cdevsw bridge + RX pump (after bt.start; giulia_debug=1 giulia_bt>=2)
  bt.cdev.status          read-only /dev/cu.bluetooth cdevsw state, RX pump & shim counters (no writes)
  bt.cdev.disable         opt-in drain/stop RX pump & remove /dev/cu.bluetooth (giulia_debug=1 giulia_bt>=2)
  bt.stop                 opt-in clean WCN7850 quiesce & BT_EN/pinmux/GCC restore (requires giulia_debug=1 giulia_bt>=2)
  screen.start            live screen with mouse/keyboard controls in browser
  screen.stop             stop screen transfer (logs and commands continue)
  screen.snapshot         save a real framebuffer screenshot as PNG
  screen.configure N FPS  maximum edge 160..2780, target FPS 1..30 (USB limited)
  input.status            actual touch/keyboard/button service availability
  keys.status             cached physical key readings, delivery counters and errors
  power.status            live EPSS domain MHz, governor state, profile, display-off and TSENS v2 C
  power.profile.eco       set EPSS CPU profile to eco (60% active / 35% idle; thermal guard enforced)
  power.profile.balanced  set EPSS CPU profile to balanced (80% active / 50% idle; default)
  power.profile.perf      set EPSS CPU profile to perf (100% active / 65% idle; thermal guard 75/85/92 C)
  battery.status          read-only PM8550B SPMI v7 / IOPMPowerSource battery & VBUS telemetry
  idle.status             PSCI CPU_SUSPEND probe, screen-off EPSS floor & Prime cluster gating stats
  platform.pas.probe      read-only SM8650 SCM64 PAS_IS_SUPPORTED probe for 9 subsystems (writes=0)
  platform.smem.status    read-only SM8650 SMEM 0x81d00000 TOC/SMP2P/GLINK & IPCC MPROC probe (writes=0)
  platform.media.status   read-only SM8650 Iris VPU/Titan 880 Cam/SN220T NFC clock-gated probe (writes=0)
  platform.nfc.probe      opt-in NXP SN220T NFC 0x28 NCI CORE_RESET probe on QUP1 SE0 (giulia_debug=1 giulia_media_probe=1)
  platform.vpu.probe      opt-in SM8650 VideoCC 0x0aaf0000 & Iris VPU v3.3 0x0aa00000 probe (giulia_debug=1 giulia_media_probe=1)
  platform.vpu.status     read-only Iris VPU v3.3 __VPU_FW pack digest & last PAS 9/HFIv2 status (writes=0)
  platform.vpu.pas        opt-in async SM8650 Iris VPU v3.3 Phase 1 MVS0C+SMMU+PAS 9+cp_probe safe test (giulia_debug=1 giulia_media_probe=1)
  platform.vpu.start      opt-in async SM8650 Iris VPU v3.3 MVS0+PAS 9+CP+HFIv2 SYS_INIT/IMAGE_VERSION bring-up (giulia_debug=1 giulia_media_probe=1)
  platform.vpu.h264_decode opt-in async SM8650 Iris VPU v3.3 320x240 H.264 IDR -> NV12 hardware decode probe (giulia_debug=1 giulia_media_probe=1)
  platform.vpu.hevc_decode opt-in async SM8650 Iris VPU v3.3 320x240 HEVC Main IDR -> NV12 hardware decode probe (giulia_debug=1 giulia_media_probe=1)
  platform.cam.probe      opt-in SM8650 Titan 880 CamCC/CPAS/ICP/CCI0 read-only HW version probe (giulia_debug=1 giulia_media_probe=1)
  platform.cam.status     read-only Titan 880 __CAM_FW pack digest, 4-camera board table & last ICP PAS 33 status (writes=0)
  platform.cam.pas        opt-in async SM8650 Titan 880 Camera ICP v2.1 PAS 33 cold-boot/CSR/shutdown test (giulia_debug=1 giulia_media_probe=1)
  platform.cam.hfi        opt-in async SM8650 Titan 880 Camera ICP v2.1 SMMU+PAS 33+HFI SYS_INIT/UBWC/PING/PC_PREP bring-up (giulia_debug=1 giulia_media_probe=1)
  platform.cam.cci_probe  opt-in SM8650 Titan 880 Camera CCI0/1/2 (0x0ac15000..0x0ac17000) HW_VERSION & reset probe (giulia_debug=1 giulia_media_probe=1)
  platform.cam.sensors    read-only Ace 5 4-camera table & SM8650 cmd-db RPMh VRM address audit (writes=0)
  platform.cam.sensor_probe opt-in read-only CCI0/1 16-bit I2C sensor Chip-ID & EEPROM probe (IMX906/IMX355/OV02B; giulia_debug=1 giulia_media_probe=1)
  display.dpu.status      read-only SM8650 GCC/DISPCC/MDSS DPU 10.0 & 100 ms INTF1 Hz probe
  display.dpu.flip        opt-in single-frame 3-slot DPU SSPP/CTL flip test & counter stats
  display.brightness 0..100  set AA577 OLED backlight DBV (0x51 hi lo, 0..0x0dbb)
  display.hz 60 / 120     opt-in AA577 8-cmd DCS refresh switch (AR pause/resume + auto-revert)
  slider.status           cached AK09970 state; worker is opt-in and requires gh=3
  slider.calibrate POSITION RADIUS  capture up/middle/down point; radius 1..32767
  slider.hid 0 / 1        explicit experimental ringer bridge after calibration
  slider.stop             stop worker and restore sensor/pins; no automatic restart
  input.release           release remote touches and held keyboard/buttons
Host commands:
  :help                  this help
  logs TOPIC             retained session logs, NOT fresh hardware queries
                         wifi gpu audio modem touch display ufs usb process panic power haptics bt platform all
  all                    queue all bounded device queries
  collect                all queries + retained RAM replay + GUI sample;
                         saves a diagnostic bundle after 15 seconds
  save                   save current session metadata and topic logs
  watch COMMAND SECONDS  periodically query (minimum 1 second)
  unwatch                stop polling
  clear                  clear screen (keep logs)
  exit / quit / :quit    close port
  shell.size COLS ROWS    set PTY dimensions before entering shell
  shell                  real PTY shell (debug kernel + staged daemon/shell)
                         Ctrl+C goes to phone; Ctrl+] leaves shell
  reg.map BASE BYTES      map explicit peripheral window (no device access)
  reg.maps / reg.unmap N  list / release mapped window
  reg.read ADDR WIDTH     one actual MMIO read (WIDTH: 8/16/32/64)
  reg.write ADDR WIDTH V  one actual MMIO write, no automatic readback
  reg.rmw ADDR WIDTH M V  read/modify/write with mask M, bits V (not atomic)
  reg.dump ADDR WIDTH N   read at most 64 consecutive registers
MMIO requires giulia_debug=1 giulia_mmio=1; operator manages clocks/power.
Up/Down: command history. Ctrl+C exits only outside shell.
'''


def redact_command(line):
    words = line.split()
    if len(words) >= 3 and words[0] == 'wifi.join':
        return f'wifi.join {words[1]} <redacted>'
    return line


def wire_command(line):
    words = line.split()
    register_arity = {'reg.map': 2, 'reg.maps': 0, 'reg.unmap': 1,
                      'reg.read': 2, 'reg.write': 3, 'reg.rmw': 4, 'reg.dump': 3,
                      'shell.size': 2}
    if words and words[0] == 'wifi.join':
        if len(words) not in (2, 3):
            raise ValueError('Usage: wifi.join <ssid> [passphrase]')
        if not 1 <= len(words[1]) <= 32:
            raise ValueError('SSID length must be 1..32 ASCII bytes.')
        if len(words) == 3 and not 8 <= len(words[2]) <= 63:
            raise ValueError('Passphrase length must be 8..63 ASCII bytes.')
    elif words and words[0] == 'haptics.buzz':
        valid = len(words) in (2, 3) and all(re.fullmatch(r'[0-9]{1,5}', w) for w in words[1:])
        if valid:
            ms = int(words[1])
            mv = int(words[2]) if len(words) == 3 else 1250
            valid = 10 <= ms <= 500 and 500 <= mv <= 3500
        if not valid:
            raise ValueError('Usage: haptics.buzz <10..500 ms> [500..3500 mV]')
    elif words and words[0] in ('slider.calibrate','slider.hid'):
        valid = (len(words)==2 and words[1] in ('0','1')) if words[0]=='slider.hid' else (
            len(words)==3 and words[1] in ('up','middle','down') and bool(re.fullmatch(r'[0-9]{1,5}',words[2])) and 1<=int(words[2])<=32767)
        if not valid: raise ValueError('Invalid slider diagnostic command.')
    elif words and words[0] in ('display.brightness','display.hz'):
        if words[0] == 'display.brightness':
            valid = len(words) == 2 and bool(re.fullmatch(r'[0-9]{1,3}', words[1])) and 0 <= int(words[1]) <= 100
        else:
            valid = len(words) == 2 and words[1] in ('60', '120')
        if not valid: raise ValueError('Invalid display command; use display.brightness 0..100 or display.hz 60|120.')
    elif words and words[0] in ('screen.configure', 'input.touch', 'input.key', 'input.button'):
        command = words[0]
        if command == 'input.button':
            valid = len(words) == 3 and words[1] in ('home','back','power','volumeup','volumedown') and words[2] in ('0','1')
        else:
            start = 2 if command == 'input.touch' else 1
            numbers = words[start:]
            valid = len(words) == {'screen.configure':3, 'input.touch':4, 'input.key':4}[command]
            valid = valid and all(re.fullmatch(r'[0-9]{1,5}', n) for n in numbers)
            if valid:
                values = [int(n) for n in numbers]
                if command == 'screen.configure':
                    valid = 160 <= values[0] <= 2780 and 1 <= values[1] <= 30
                elif command == 'input.touch':
                    valid = words[1] in ('down','move','up','cancel') and all(0 <= n <= 65535 for n in values)
                else:
                    valid = 4 <= values[0] <= 231 and values[1] in (0,1) and 0 <= values[2] <= 255
        if not valid:
            raise ValueError('Invalid screen/input command; use :help.')
    elif words and words[0] == 'gpu.dev':
        if len(words)!=7 or any(not re.fullmatch(r'(?:0x[0-9a-f]+|[0-9]+)', x) for x in words[1:]):
            raise ValueError('Invalid GPU development command')
        if any(int(x,16 if x.startswith('0x') else 10)>0xffffffff for x in words[1:]):
            raise ValueError('GPU development argument overflow')
    elif words and words[0] in register_arity:
        if (len(words) != register_arity[words[0]] + 1 or
                any(not re.fullmatch(r'(?:0[xX][0-9a-fA-F]+|[0-9]+)', x) for x in words[1:])):
            raise ValueError('Invalid register syntax; use :help.')
        if any(int(x, 16 if x.lower().startswith('0x') else 10) > (1 << 64)-1 for x in words[1:]):
            raise ValueError('Register argument exceeds 64 bits.')
        values = [int(x,16 if x.lower().startswith('0x') else 10) for x in words[1:]]
        command = words[0]
        if command == 'shell.size':
            if any(not x.isdecimal() for x in words[1:]) or any(not 1 <= x <= 1000 for x in values):
                raise ValueError('Shell size requires decimal columns/rows in 1..1000.')
        elif command in ('reg.read','reg.write','reg.rmw','reg.dump'):
            address,width = values[:2]
            if width not in (8,16,32,64) or address % (width//8):
                raise ValueError('Width must be 8/16/32/64 and address naturally aligned.')
            if command in ('reg.write','reg.rmw') and any(x >= 1 << width for x in values[2:]):
                raise ValueError('Value/mask exceeds selected register width.')
            if command == 'reg.rmw' and values[3] & ~values[2]:
                raise ValueError('RMW bits must be contained in the mask.')
            if command == 'reg.dump' and (not 1 <= values[2] <= 64 or address+(values[2]-1)*(width//8) >= 1 << 64):
                raise ValueError('Dump length must be 1..64 without address overflow.')
        elif command == 'reg.map':
            address,size = values
            if not 0x100000 <= address < 0x80000000 or not 0 < size <= 0x10000 or address+size > 0x80000000:
                raise ValueError('Map must fit the low peripheral aperture, maximum 64 KiB.')
            if address % 4096 or size % 4096:
                raise ValueError('Map must be page aligned; the kernel enforces its actual page size.')
        elif command == 'reg.unmap' and values[0] >= 16:
            raise ValueError('Mapping slot must be 0..15.')
    elif line not in DEVICE_COMMANDS:
        raise ValueError('Unknown diagnostic command; use :help, or enter shell for userspace commands.')
    if len(line) > 63 or any(ord(c)<32 or ord(c)>126 for c in line):
        raise ValueError('Kernel command limit is 63 printable ASCII bytes.')
    return (line + '\n').encode('ascii')


class ShellWire:
    """Incremental raw-mode markers, including every possible USB split."""
    BEGIN = b'\r\nGIULIA SHELL BEGIN\r\n'
    END = b'\r\nGIULIA SHELL END\r\n'

    def __init__(self):
        self.active = False
        self.pending = b''

    def feed(self, data):
        self.pending += data
        events = []
        while self.pending:
            marker = self.END if self.active else self.BEGIN
            at = self.pending.find(marker)
            if at >= 0:
                if at:
                    events.append(('raw' if self.active else 'log', self.pending[:at]))
                self.pending = self.pending[at+len(marker):]
                self.active = not self.active
                events.append(('begin' if self.active else 'end', b''))
                continue
            keep = 0
            for length in range(1, min(len(marker), len(self.pending)+1)):
                if self.pending.endswith(marker[:length]):
                    keep = length
            ready = self.pending[:-keep] if keep else self.pending
            self.pending = self.pending[-keep:] if keep else b''
            if ready:
                events.append(('raw' if self.active else 'log', ready))
            break
        return events


class WindowsConsole:
    def __init__(self):
        import ctypes
        from ctypes import wintypes
        self.k = ctypes.WinDLL('kernel32', use_last_error=True)
        self.k.GetStdHandle.argtypes = [wintypes.DWORD]
        self.k.GetStdHandle.restype = wintypes.HANDLE
        self.k.GetConsoleMode.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        self.k.SetConsoleMode.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        self.handles = [self.k.GetStdHandle(-10 & 0xffffffff), self.k.GetStdHandle(-11 & 0xffffffff)]
        self.modes = []
        for h in self.handles:
            mode = wintypes.DWORD()
            if not self.k.GetConsoleMode(h, ctypes.byref(mode)):
                raise OSError('Raw shell requires Windows console input/output.')
            self.modes.append(mode.value)

    def raw(self, enabled):
        if enabled:
            if not self.k.SetConsoleMode(self.handles[0], self.modes[0] & ~7):
                raise OSError('Cannot enable raw keyboard mode.')
            if not self.k.SetConsoleMode(self.handles[1], self.modes[1] | 4):
                self.restore()
                raise OSError('Cannot enable VT terminal output.')
        else:
            self.restore()

    def restore(self):
        for handle, mode in zip(self.handles, self.modes):
            self.k.SetConsoleMode(handle, mode)


def safe_text(text):
    return ''.join(c for c in text if c in '\n\r\t' or (ord(c) >= 32 and not 127 <= ord(c) <= 159))


def matching_ports(ports):
    return [p.device for p in ports if p.vid == 0x1209 and p.pid == 0x0001
            and p.serial_number == 'ACE5DBG001']


class Capture:
    def __init__(self, root):
        root.mkdir(parents=True, exist_ok=True)
        self.root = root / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
        self.root.mkdir()
        self.part = 0
        self.stream = (self.root / 'device-000.log').open('xb')
        self.decoder = codecs.getincrementaldecoder('utf-8')('replace')
        self.lines = deque(maxlen=20000)
        self.pending = ''
        self.events = []
        self.total = 0
        self.screen_wire = ScreenWire()
        self.screen_store = ScreenStore(self.root / 'screens')
        self.screen_control = ScreenControl(self.screen_store)
        self.viewer = None
        self.last_text = b''
        self.screen_notices = deque()

    def feed(self, data):
        incoming = len(data)
        data, frames = self.screen_wire.feed(data)
        self.last_text = data
        for frame in frames:
            path = self.screen_store.receive(frame)
            if frame[1] or self.screen_store.info['frames'] == 1:
                self.screen_notices.append('Screen PNG: ' + str(path.resolve()))
        if self.screen_wire.last_event == 'stop':
            self.screen_store.set_state('screen transfer stopped; last frame retained')
        if self.stream.tell() + len(data) > 32 * 1024 * 1024:
            self.stream.close()
            self.part += 1
            self.stream = (self.root / f'device-{self.part:03}.log').open('xb')
        self.stream.write(data)
        self.stream.flush()
        self.total += incoming
        text = self.decoder.decode(data)
        chunks = (self.pending + text).split('\n')
        self.lines.extend(chunks[:-1])
        for record in chunks[:-1]:
            self.screen_control.observe(record.rstrip('\r'))
        self.pending = chunks[-1]
        # Bound an unterminated line from a noisy device.
        if len(self.pending) > 16384:
            self.lines.append(self.pending[:16384])
            self.pending = self.pending[-16384:]
        return safe_text(text)

    def filtered(self, topic):
        if topic not in TOPICS:
            raise ValueError('Topics: ' + ' '.join(TOPICS))
        return [line for line in [*self.lines, self.pending] if re.search(TOPICS[topic], line, re.I)]

    def save(self, port):
        for topic in TOPICS:
            (self.root / f'{topic}.txt').write_text('\n'.join(self.filtered(topic)), encoding='utf-8')
        (self.root / 'session.json').write_text(json.dumps({
            'port': port, 'bytes': self.total, 'commands': self.events,
            'topic_source': 'last 20000 session log lines; historical, not live snapshots',
            'raw_logs': self.part + 1,
            'screen_binary_separated': True,
            'screen_frames': self.screen_store.info['frames'],
            'screen_decode_errors': self.screen_wire.errors,
        }, indent=2), encoding='utf-8')
        return self.root

    def close(self):
        self.screen_control.set_connection('disconnected')
        self.stream.close()
        if self.viewer:
            self.viewer.close()

    def preview(self):
        if self.viewer is None:
            self.viewer = ScreenViewer(self.screen_store, self.screen_control)
            self.viewer.open()
        return self.viewer.url


class Commands:
    def __init__(self, capture, port):
        self.capture, self.port = capture, port
        self.queue = deque()
        self.watch = None
        self.next_watch = 0
        self.next_send = 0
        self.save_at = None
        self.shell_deadline = None
        self.reboot_sent = False
        self.screen_started = False
        self.next_control = 0

    def accept(self, line):
        words = line.strip().split()
        if not words:
            return ''
        cmd = words[0]
        if cmd in ('exit', 'quit', ':quit'):
            return None
        if cmd == ':help':
            return HELP
        if cmd == 'logs' and len(words) == 2:
            return '[HISTORICAL SESSION LOGS]\n' + ('\n'.join(self.capture.filtered(words[1])) or 'No matching records captured.')
        if cmd == 'save':
            return 'Saved: ' + str(self.capture.save(self.port))
        if cmd == 'unwatch':
            self.watch = None
            return 'Polling stopped.'
        if cmd == 'watch' and len(words) == 3:
            wire_command(words[1])
            if words[1] in ('replay', 'sample', 'shell','wifi.start','wifi.leave','wifi.join','wifi.scan','wifi.scan_passive','wifi.scan_5g_hdr_only','wifi.scan_5g_cap500','wifi.scan_5g_all','wifi.scan_dual','gpu.observe','gpu.cmddb','gpu.gmu.probe','gpu.a750.start','gpu.a750.ring','gpu.a750.ib1','gpu.a750.online','gpu.a750.offline','gpu.a750.uc_smoke','gpu.a750.uc_compute','platform.pas.probe','platform.nfc.probe','platform.vpu.probe','platform.vpu.pas','platform.vpu.start','platform.vpu.h264','platform.vpu.h264_decode','platform.vpu.hevc_decode','platform.cam.probe','platform.cam.pas','platform.cam.hfi','platform.cam.cci_probe','platform.cam.sensor_probe','reboot.fastboot','haptics.buzz','bt.probe','bt.start','bt.info','bt.scan','bt.cdev.enable','bt.cdev.disable','bt.stop','screen.start','screen.stop','audio.amp.probe','audio.adsp.start','audio.adsp.stop','audio.adsp.spf','audio.adsp.tone','audio.adsp.chime','audio.adsp.bridge','audio.adsp.bridge_stop','audio.adsp.sensors','audio.start','audio.stop','audio.test','slider.stop','modem.start','modem.stop','modem.suspend','modem.resume','modem.mpss.start','modem.mpss.stop','display.dpu.flip','usb.ncm.txtest','usb.ncm.ping','usb.ncm.probe','usb.ncm.ipv4','usb.ncm.renotify','idle.ret.probe','power.profile.eco','power.profile.balanced','power.profile.perf') or words[1].startswith('reg.'):
                raise ValueError('Use replay/sample/shell/MMIO explicitly, not periodic polling.')
            seconds = float(words[2])
            if not 1 <= seconds <= 86400:
                raise ValueError('Polling interval must be 1..86400 seconds.')
            self.watch = (words[1], seconds)
            self.next_watch = 0
            return 'Polling enabled.'
        if cmd in ('all', 'collect') and len(words) == 1:
            if self.queue or self.save_at is not None:
                raise ValueError('A collection is already pending.')
            self.watch = None
            self.queue.extend(('features','info','uptime','memory','ps','bootargs','display','usb','ufs','power.status','gpu.status','modem.status','status'))
            if cmd == 'collect':
                self.queue.extend(('replay','sample'))
                self.save_at = time.monotonic() + 15
            return 'Queries queued; old kernels will report unsupported commands.'
        if len(self.queue) >= 32:
            raise ValueError('Command queue full; wait for pending queries.')
        wire_command(line)
        if self.reboot_sent:
            raise ValueError('Reboot already sent; wait for Fastboot.')
        if line == 'reboot.fastboot':
            if self.queue or self.save_at is not None or self.shell_deadline is not None:
                raise ValueError('Wait for pending commands before rebooting.')
            self.watch = None
            self.capture.screen_control.set_connection('reboot')
        if line == 'shell':
            if self.queue or self.save_at is not None or self.shell_deadline is not None:
                raise ValueError('Wait for pending commands before entering shell.')
            self.watch = None
            self.capture.screen_control.set_connection('shell')
        self.queue.append(line)
        if line == 'screen.start':
            return 'Live screen viewer: ' + self.capture.preview()
        return ''

    def tick(self, serial):
        now = time.monotonic()
        if self.watch and now >= self.next_watch and not self.queue:
            self.queue.append(self.watch[0])
            self.next_watch = now + self.watch[1]
        if self.queue and now >= self.next_send:
            command = self.queue.popleft()
            data = wire_command(command)
            if serial.write(data) != len(data):
                raise OSError('Incomplete command write; reconnect before retrying.')
            self.capture.events.append({'time': datetime.now().isoformat(), 'sent': redact_command(command)})
            if command == 'shell':
                self.shell_deadline = now + 5
                self.screen_started = False
            if command == 'screen.start':
                self.screen_started = True
                self.capture.screen_control.request_status()
            if command == 'screen.stop':
                self.screen_started = False
                self.capture.screen_control.handle({'action': 'control', 'enabled': False})
            if command == 'reboot.fastboot':
                self.reboot_sent = True
            self.next_send = now + 0.4
        elif now >= self.next_control:
            command = self.capture.screen_control.poll(now)
            if command:
                data = wire_command(command)
                if serial.write(data) != len(data):
                    raise OSError('Incomplete screen control write; reconnect before retrying.')
                # Movement is transient; retaining every pointer/heartbeat would
                # grow session metadata for the entire duration of mirroring.
                if not command.startswith('input.'):
                    self.capture.events.append({'time': datetime.now().isoformat(), 'sent': redact_command(command)})
                if command == 'screen.start':
                    self.screen_started = True
                elif command == 'screen.stop':
                    self.screen_started = False
                self.next_control = now + 0.01
        if self.save_at is not None and now >= self.save_at and not self.queue:
            self.save_at = None
            return 'Saved: ' + str(self.capture.save(self.port))
        return ''


def reboot_acknowledged(capture):
    return any('GIULIA REBOOT: resetting target=fastboot disks=shutdown-complete' in line
               for line in [*capture.lines, capture.pending])


def reboot_failed(capture):
    return any('GIULIA REBOOT: PSCI SYSTEM_RESET returned=' in line or
               'GIULIA REBOOT: shutdown returned=' in line
               for line in [*capture.lines, capture.pending])


def wait_fastboot(serial_number, timeout, runner=subprocess.run,
                  now=time.monotonic, sleep=time.sleep):
    deadline = now() + timeout
    while now() < deadline:
        try:
            result = runner(['fastboot', 'devices'], capture_output=True, text=True,
                            timeout=min(3, max(.1, deadline-now())), check=False)
            if result.returncode == 0 and any(
                    line.split() == [serial_number, 'fastboot'] for line in result.stdout.splitlines()):
                print('Fastboot verified for the requested device.', flush=True)
                return 0
        except subprocess.TimeoutExpired:
            pass
        sleep(min(.5, max(0, deadline-now())))
    raise TimeoutError('Requested device did not appear in Fastboot before the timeout.')


@contextmanager
def stop_screen_session(serial, active, control=None):
    try:
        yield
    finally:
        if control:
            # This runs before closing the sole serial connection. The kernel
            # also releases input on DTR loss and its independent lease timeout.
            try:
                if control.available and control.connection == 'diagnostic':
                    serial.write(wire_command('input.release'))
            except OSError:
                pass
            control.set_connection('disconnected')
        if active():
            try:
                serial.write(wire_command('screen.stop'))
            except OSError:
                pass  # Disconnect also stops the kernel producer.


def run(args, serial_module, ports):
    if args.list:
        for p in ports:
            print(f'{p.device}: {p.description} [{p.hwid}]')
        return 0
    found = matching_ports(ports)
    port = args.port or (found[0] if len(found) == 1 else None)
    if not port:
        raise ValueError('No unique Ace 5 CDC port online. Use --list and --port COM21.')
    if not args.command and (os.name != 'nt' or not sys.stdin.isatty()):
        raise ValueError('Interactive mode requires Windows CMD; use --command for scripted capture.')
    capture = Capture(Path(args.output).resolve())
    console = None
    reboot_disconnected = False
    commands = None
    try:
        # pySerial defaults to DTR/RTS asserted; CDC transmits only while DTR is set.
        with serial_module.Serial(port, 115200, timeout=0, write_timeout=2) as serial, \
                stop_screen_session(serial, lambda: commands is not None and commands.screen_started, capture.screen_control):
            commands = Commands(capture, port)
            print(f'Connected {port}. Logs: {capture.root}\n' + HELP)
            line = ''
            history = []
            history_index = 0
            def show(text):
                if not text:
                    return
                text = safe_text(text)
                if not args.command:
                    print('\r' + ' ' * (len(line) + 6) + '\r', end='')
                print(text, end='' if text.endswith('\n') else '\n', flush=True)
                if not args.command:
                    print('ace5> ' + line, end='', flush=True)
            if args.command:
                if getattr(args, 'max_size', None) is not None or getattr(args, 'max_fps', None) is not None:
                    show(commands.accept(f'screen.configure {args.max_size or 695} {args.max_fps or 1}'))
                show(commands.accept(args.command))
            else:
                import msvcrt
                print('ace5> ', end='', flush=True)
            end = time.monotonic() + args.seconds
            extended = False
            wire = ShellWire()
            log_decoder = codecs.getincrementaldecoder('utf-8')('replace')
            if not args.command:
                console = WindowsConsole()
            while not args.command or time.monotonic() < end:
                try:
                    data = serial.read(min(serial.in_waiting, 16384))
                except (OSError, serial_module.SerialException):
                    if not commands.reboot_sent or not reboot_acknowledged(capture) or reboot_failed(capture):
                        raise
                    reboot_disconnected = True
                    show('USB disconnected after the kernel completed shutdown for Fastboot.')
                    break
                if data:
                    capture.feed(data)
                    if commands.reboot_sent and reboot_failed(capture):
                        raise OSError('Kernel reset returned without rebooting; inspect the saved log.')
                    while capture.screen_notices:
                        show(capture.screen_notices.popleft())
                    for kind, chunk in wire.feed(capture.last_text):
                        if kind == 'log':
                            show(safe_text(log_decoder.decode(chunk)))
                        elif kind == 'begin':
                            commands.shell_deadline = None
                            capture.screen_control.set_connection('shell')
                            if console:
                                console.raw(True)
                            print('\r\n[Phone PTY: Ctrl+] returns to debugger]\r', flush=True)
                        elif kind == 'raw':
                            sys.stdout.buffer.write(chunk)
                            sys.stdout.buffer.flush()
                        else:
                            capture.screen_control.set_connection('diagnostic')
                            capture.screen_control.request_status()
                            if console:
                                console.raw(False)
                            print('\r\n[Shell ended]', flush=True)
                            if not args.command:
                                print('ace5> ', end='', flush=True)
                if not wire.active:
                    show(commands.tick(serial))
                    if commands.shell_deadline and time.monotonic() >= commands.shell_deadline:
                        commands.shell_deadline = None
                        capture.screen_control.set_connection('diagnostic')
                        show('Shell did not start. Check giulia_debug=1 and the installed daemon/shell.')
                if not args.command and msvcrt.kbhit():
                    key = msvcrt.getwch()
                    if wire.active:
                        if key in ('\x00', '\xe0'):
                            extended = True
                            continue
                        if extended:
                            extended = False
                            encoded = {'H':b'\x1b[A','P':b'\x1b[B','M':b'\x1b[C','K':b'\x1b[D',
                                       'G':b'\x1b[H','O':b'\x1b[F','S':b'\x1b[3~',
                                       'I':b'\x1b[5~','Q':b'\x1b[6~'}.get(key,b'')
                        else:
                            encoded = key.encode('utf-8', errors='replace')
                        if encoded and serial.write(encoded) != len(encoded):
                            raise OSError('Incomplete shell input write.')
                        continue
                    if commands.shell_deadline:
                        # Do not accidentally interpret shell input as a kernel command.
                        if key == '\x03':
                            serial.write(b'\x1d')
                            break
                        continue
                    if key in ('\x00', '\xe0'):
                        extended = True
                        continue
                    if extended:
                        extended = False
                        if key in ('H', 'P'):
                            history_index = max(0, min(len(history), history_index + (-1 if key == 'H' else 1)))
                            previous = len(line)
                            line = history[history_index] if history_index < len(history) else ''
                            print('\r' + ' ' * (previous + 6) + '\race5> ' + line, end='', flush=True)
                        continue
                    if key == '\x03':
                        break
                    if key == '\r':
                        print()
                        command, line = line.strip(), ''
                        if command:
                            history.append(redact_command(command))
                            history = history[-100:]
                            history_index = len(history)
                        if command == 'clear':
                            os.system('cls')
                            show('Screen cleared; logs retained.')
                        else:
                            try:
                                reply = commands.accept(command)
                                if reply is None:
                                    break
                                show((reply or 'Queued.') if command else '')
                            except ValueError as error:
                                show(str(error))
                        if not command:
                            print('ace5> ', end='', flush=True)
                    elif key == '\b' and line:
                        line = line[:-1]
                        print('\b \b', end='', flush=True)
                    elif 32 <= ord(key) <= 126 and len(line) < 120:
                        line += key
                        print(key, end='', flush=True)
                time.sleep(0.01)
            if args.command == 'reboot.fastboot' and (
                    not reboot_acknowledged(capture) or reboot_failed(capture) or not reboot_disconnected):
                raise TimeoutError('Kernel did not complete the Fastboot reset and disconnect; inspect the saved log.')
    finally:
        if console:
            console.restore()
        try:
            capture.save(port)
        finally:
            capture.close()
        print(f'\nSaved session: {capture.root}')
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port')
    parser.add_argument('--list', action='store_true')
    parser.add_argument('--command', help='One command, or collect/all')
    parser.add_argument('--seconds', type=float, default=20)
    parser.add_argument('--fastboot-serial', help='For reboot.fastboot: wait for this exact Fastboot device before success')
    parser.add_argument('--output', default=str(Path(__file__).resolve().parent / '../out/terminal'))
    parser.add_argument('-m', '--max-size', type=int, help='Maximum mirrored edge, 160..2780; keeps panel aspect ratio')
    parser.add_argument('--max-fps', type=int, help='Target capture rate, 1..30; actual rate depends on USB bandwidth')
    args = parser.parse_args()
    if not 1 <= args.seconds <= 86400:
        parser.error('--seconds must be 1..86400')
    if args.max_size is not None and not 160 <= args.max_size <= 2780:
        parser.error('--max-size must be 160..2780')
    if args.max_fps is not None and not 1 <= args.max_fps <= 30:
        parser.error('--max-fps must be 1..30')
    if (args.max_size is not None or args.max_fps is not None) and args.command not in ('screen.start','screen.snapshot'):
        parser.error('--max-size/--max-fps require --command screen.start or screen.snapshot')
    if args.command == 'shell':
        parser.error('Use interactive mode for shell; --command cannot control a PTY.')
    if args.fastboot_serial:
        if args.command != 'reboot.fastboot':
            parser.error('--fastboot-serial requires --command reboot.fastboot')
        if not shutil.which('fastboot'):
            parser.error('fastboot must be on PATH to verify the reboot')
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        print('Install dependency in CMD: python -m pip install pyserial==3.5', file=sys.stderr)
        return 2
    try:
        result = run(args, serial, list(list_ports.comports()))
        if not result and args.fastboot_serial:
            return wait_fastboot(args.fastboot_serial, args.seconds)
        return result
    except KeyboardInterrupt:
        return 130
    except (OSError, ValueError, serial.SerialException) as error:
        print(f'Error: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
