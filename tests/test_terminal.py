import importlib.util
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('terminal', ROOT/'scripts/debug_terminal.py')
terminal = importlib.util.module_from_spec(spec)
spec.loader.exec_module(terminal)


class Terminal(unittest.TestCase):
    def test_identity_does_not_select_unrelated_adapters(self):
        ports = [SimpleNamespace(device='COM1',vid=0x1209,pid=1,serial_number='other'),
                 SimpleNamespace(device='COM2',vid=0x1209,pid=1,serial_number='ACE5DBG001')]
        self.assertEqual(terminal.matching_ports(ports), ['COM2'])

    def test_commands_reject_injection(self):
        for command in ('ping\nreplay', 'x'*64, 'ls', 'reboot', 'write 0x1000 1'):
            with self.assertRaises(ValueError):
                terminal.wire_command(command)
        self.assertEqual(terminal.wire_command('ps'), b'ps\n')

    def test_hfi_diagnostic_commands(self):
        for name in ('pin', 'status', 'query', 'poll', 'log'):
            command = 'gpu.hfi.' + name
            self.assertEqual(terminal.wire_command(command), (command + '\n').encode())
            for suffix in (' now', ';ping', '\nping'):
                with self.assertRaises(ValueError):
                    terminal.wire_command(command + suffix)
        for command in ('gpu.hfi.start', 'gpu.hfi.unpin', 'gpu.hfi'):
            with self.assertRaises(ValueError):
                terminal.wire_command(command)

    def test_gpu_g3_probe_commands_require_exact_syntax_and_stay_explicit(self):
        for command in ('gpu.cmddb', 'gpu.gmu.probe', 'gpu.a750.start', 'gpu.a750.ring', 'gpu.a750.ib1', 'gpu.a750.online', 'gpu.a750.offline'):
            self.assertEqual(terminal.wire_command(command), (command + '\n').encode())
            for suffix in (' now', ';ping', '\nping'):
                with self.assertRaises(ValueError):
                    terminal.wire_command(command + suffix)
        for command in ('gpu.cmddb.write', 'gpu.gmu.reset', 'gpu.gmu', 'gpu.a750.stop', 'gpu.a750'):
            with self.assertRaises(ValueError):
                terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                for command in ('gpu.cmddb', 'gpu.gmu.probe', 'gpu.a750.start', 'gpu.a750.ring', 'gpu.a750.ib1', 'gpu.a750.online', 'gpu.a750.offline'):
                    with self.assertRaises(ValueError):
                        commands.accept(f'watch {command} 1')
                commands.accept('all')
                self.assertNotIn('gpu.cmddb', commands.queue)
                self.assertNotIn('gpu.gmu.probe', commands.queue)
                self.assertNotIn('gpu.a750.start', commands.queue)
                self.assertNotIn('gpu.a750.ring', commands.queue)
                self.assertNotIn('gpu.a750.ib1', commands.queue)
                self.assertNotIn('gpu.a750.online', commands.queue)
                self.assertNotIn('gpu.a750.offline', commands.queue)
            finally:
                capture.close()

    def test_keys_status_is_exact_read_only_query_and_can_be_watched(self):
        self.assertEqual(terminal.wire_command('keys.status'), b'keys.status\n')
        for command in ('keys.status now', 'keys.status;ping', 'keys.status\nping', 'keys.start'):
            with self.assertRaises(ValueError): terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                self.assertEqual(commands.accept('watch keys.status 2'), 'Polling enabled.')
                self.assertEqual(commands.watch, ('keys.status', 2))
            finally:
                capture.close()

    def test_power_status_is_exact_read_only_query_and_topic_matched(self):
        self.assertEqual(terminal.wire_command('power.status'), b'power.status\n')
        for command in ('power.status now', 'power.status;ping', 'power.status\nping', 'power.set 3'):
            with self.assertRaises(ValueError): terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                capture.feed(b'GIULIA POWER: mode=3 state=active profile=balanced thermal=normal\nGIULIA CPUFREQ: gov active->idle\n')
                matched = capture.filtered('power')
                self.assertEqual(len(matched), 2)
                commands = terminal.Commands(capture, 'fake')
                self.assertEqual(commands.accept('watch power.status 2'), 'Polling enabled.')
                self.assertEqual(commands.watch, ('power.status', 2))
            finally:
                capture.close()

    def test_power_profile_commands_exact_and_non_watchable(self):
        for cmd in ('power.profile.eco', 'power.profile.balanced', 'power.profile.perf'):
            self.assertEqual(terminal.wire_command(cmd), (cmd + '\n').encode('ascii'))
            self.assertIn(cmd, terminal.HELP)
            for bad in (cmd + ' now', cmd + ';ping', cmd + '\nping'):
                with self.assertRaises(ValueError):
                    terminal.wire_command(bad)
        for bad in ('power.profile', 'power.profile 2', 'power.profile.turbo', 'power.profile.max'):
            with self.assertRaises(ValueError):
                terminal.wire_command(bad)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                capture.feed(b'GIULIA CPUFREQ: profile balanced->perf\n'
                             b'GIULIA POWER: profile=perf active_pct=100 idle_pct=65 mode=3\n')
                self.assertEqual(len(capture.filtered('power')), 2)
                commands = terminal.Commands(capture, 'fake')
                for no_watch in ('power.profile.eco', 'power.profile.balanced', 'power.profile.perf'):
                    with self.assertRaises(ValueError):
                        commands.accept(f'watch {no_watch} 2')
                commands.accept('all')
                for explicit in ('power.profile.eco', 'power.profile.balanced', 'power.profile.perf'):
                    self.assertNotIn(explicit, commands.queue)
            finally:
                capture.close()

    def test_platform_pas_probe_and_smem_status_commands(self):
        self.assertEqual(terminal.wire_command('platform.pas.probe'), b'platform.pas.probe\n')
        self.assertEqual(terminal.wire_command('platform.smem.status'), b'platform.smem.status\n')
        self.assertEqual(terminal.wire_command('platform.media.status'), b'platform.media.status\n')
        self.assertEqual(terminal.wire_command('platform.nfc.probe'), b'platform.nfc.probe\n')
        self.assertEqual(terminal.wire_command('platform.vpu.probe'), b'platform.vpu.probe\n')
        self.assertEqual(terminal.wire_command('platform.vpu.status'), b'platform.vpu.status\n')
        self.assertEqual(terminal.wire_command('platform.vpu.pas'), b'platform.vpu.pas\n')
        self.assertEqual(terminal.wire_command('platform.vpu.start'), b'platform.vpu.start\n')
        self.assertEqual(terminal.wire_command('platform.cam.probe'), b'platform.cam.probe\n')
        for command in ('platform.pas.probe now', 'platform.smem.status now', 'platform.media.status now',
                        'platform.nfc.probe now', 'platform.vpu.probe now',
                        'platform.vpu.status now', 'platform.vpu.pas now', 'platform.vpu.start now', 'platform.cam.probe now',
                        'platform.pas.probe;ping', 'platform.smem.status\nping', 'platform.media.status;ping',
                        'platform.nfc.probe;ping', 'platform.vpu.probe\nping',
                        'platform.vpu.pas;ping', 'platform.vpu.start;ping', 'platform.cam.probe\nping',
                        'platform.media.status\nping', 'platform.media.write',
                        'platform.pas.reset', 'platform.smem.write', 'platform.unknown'):
            with self.assertRaises(ValueError):
                terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                capture.feed(b'GIULIA PLATFORM: pas.probe rc=0 smc64=1 pil_avail=0x3f adsp=1 writes=0\n'
                             b'GIULIA PLATFORM: smem.status pa=0x81d00000 smem_rc=0 toc=1 writes=0\n'
                             b'GIULIA MEDIA: iris(st=gcc-off,ahb=0,mvs0c=0,mvs0=0,fw=0) cam(st=gcc-off,ahb=0,titan=0,ver=-,icp=0,i2c3=0) nfc(st=clk-off,i2c=0,ven=0,irq=0,gate=0x63) reads=48 writes=0\n'
                             b'GIULIA NFC: probe rc=0 step=0 xport=geni-fifo addr=0x28 ack=1 nci_ok=1 ver=0x20 mfg=0x4 restored=1\n'
                             b'GIULIA VPU: probe rc=0 step=0 vcc=1 mvs0c(on=1,rpmh=0,clk=1) iris(ok=1,ver=0x80100000) restored=1\n'
                             b'GIULIA IRIS VPU: phase=sys-ready rc=ok pas9=1 auth=1 hw=0x80100000 imgver=vpu33\n'
                             b'GIULIA CAM: probe rc=0 step=0 camcc=1 titan(on=1,rpmh=0) cpas(ok=1,cam=0x88000000) restored=1\n')
                self.assertEqual(len(capture.filtered('platform')), 7)
                commands = terminal.Commands(capture, 'fake')
                for no_watch in ('platform.pas.probe', 'platform.nfc.probe', 'platform.vpu.probe',
                                 'platform.vpu.pas', 'platform.vpu.start', 'platform.cam.probe'):
                    with self.assertRaises(ValueError):
                        commands.accept(f'watch {no_watch} 2')
                self.assertEqual(commands.accept('watch platform.smem.status 2'), 'Polling enabled.')
                self.assertEqual(commands.accept('watch platform.media.status 2'), 'Polling enabled.')
                self.assertEqual(commands.accept('watch platform.vpu.status 2'), 'Polling enabled.')
                commands.watch = None
                commands.accept('all')
                for explicit in ('platform.pas.probe', 'platform.smem.status', 'platform.media.status',
                                 'platform.nfc.probe', 'platform.vpu.probe', 'platform.vpu.status',
                                 'platform.vpu.pas', 'platform.vpu.start', 'platform.cam.probe'):
                    self.assertNotIn(explicit, commands.queue)
            finally:
                capture.close()

    def test_slider_commands_require_explicit_positions_and_bounds(self):
        for command in ('slider.status','slider.stop','slider.calibrate up 1',
                        'slider.calibrate middle 32767','slider.calibrate down 100','slider.hid 0','slider.hid 1'):
            self.assertEqual(terminal.wire_command(command),(command+'\n').encode())
        for command in ('slider.start','slider.calibrate up 0','slider.calibrate down 32768',
                        'slider.calibrate top 100','slider.hid 2','slider.status\nping','slider.hid 1;ping'):
            with self.assertRaises(ValueError): terminal.wire_command(command)

    def test_display_dpu_brightness_and_hz_wire_validation(self):
        for command in ('display.dpu.status', 'display.dpu.flip', 'display.brightness 0', 'display.brightness 50',
                        'display.brightness 100', 'display.hz 60', 'display.hz 120'):
            self.assertEqual(terminal.wire_command(command), (command + '\n').encode())
        for command in ('display.dpu.status now', 'display.dpu.flip now', 'display.dpu.flip 1', 'display.dpu.flip;ping',
                        'display.brightness', 'display.brightness -1',
                        'display.brightness 101', 'display.brightness 0x32', 'display.brightness 50 extra',
                        'display.hz', 'display.hz 90', 'display.hz 144', 'display.hz 120;ping',
                        'display.hz 60\nping', 'display.unknown'):
            with self.assertRaises(ValueError):
                terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                with self.assertRaises(ValueError):
                    commands.accept('watch display.dpu.flip 2')
                commands.accept('all')
                self.assertNotIn('display.dpu.flip', commands.queue)
            finally:
                capture.close()

    def test_haptics_commands_validate_read_only_probe_and_buzz_bounds(self):
        self.assertEqual(terminal.wire_command('haptics.status'), b'haptics.status\n')
        for command in ('haptics.buzz 10', 'haptics.buzz 500', 'haptics.buzz 40 500', 'haptics.buzz 80 3500'):
            self.assertEqual(terminal.wire_command(command), (command + '\n').encode())
        for command in ('haptics.status now', 'haptics.buzz', 'haptics.buzz 9', 'haptics.buzz 501',
                        'haptics.buzz 50 499', 'haptics.buzz 50 3501', 'haptics.buzz 50 1250 extra',
                        'haptics.buzz 50;ping', 'haptics.buzz 50\nping', 'haptics.start'):
            with self.assertRaises(ValueError): terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                self.assertEqual(commands.accept('watch haptics.status 2'), 'Polling enabled.')
                with self.assertRaises(ValueError):
                    commands.accept('watch haptics.buzz 2')
            finally:
                capture.close()

    def test_bt_commands_validate_read_only_status_and_opt_in_probe(self):
        for ok_cmd in ('bt.status', 'bt.probe', 'bt.start', 'bt.info', 'bt.scan',
                       'bt.ext_scan', 'bt.inquiry', 'bt.shim_test',
                       'bt.cdev.enable', 'bt.cdev.status', 'bt.cdev.disable', 'bt.stop'):
            self.assertEqual(terminal.wire_command(ok_cmd), (ok_cmd + '\n').encode('ascii'))
        for command in ('bt.status now', 'bt.probe now', 'bt.probe;ping', 'bt.status\nping',
                        'bt.start now', 'bt.info now', 'bt.scan 5', 'bt.stop now', 'bt.reset',
                        'bt.cdev.enable now', 'bt.cdev.status now', 'bt.cdev.disable now', 'bt.cdev.open'):
            with self.assertRaises(ValueError): terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                capture.feed(b'GIULIA BT: status probe=0 clocks_on=1 se_probed=1 hw_ready=1 writes=0\n')
                self.assertEqual(len(capture.filtered('bt')), 1)
                commands = terminal.Commands(capture, 'fake')
                self.assertEqual(commands.accept('watch bt.status 2'), 'Polling enabled.')
                self.assertEqual(commands.accept('watch bt.cdev.status 2'), 'Polling enabled.')
                for no_watch in ('bt.probe', 'bt.start', 'bt.info', 'bt.scan',
                                 'bt.cdev.enable', 'bt.cdev.disable', 'bt.stop'):
                    with self.assertRaises(ValueError):
                        commands.accept('watch ' + no_watch + ' 2')
                commands.watch = None
                commands.accept('all')
                for explicit in ('bt.probe', 'bt.start', 'bt.info', 'bt.scan',
                                 'bt.cdev.enable', 'bt.cdev.disable', 'bt.stop'):
                    self.assertNotIn(explicit, commands.queue)
            finally:
                capture.close()

    def test_split_utf8_and_historical_topic_export(self):
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                data = 'GIULIA WIFI: 测试\nGIULIA GPU: ready\n'.encode()
                a = capture.feed(data[:14])
                b = capture.feed(data[14:])
                self.assertEqual(a+b, data.decode())
                capture.save('COM2')
                self.assertEqual((capture.root/'device-000.log').read_bytes(), data)
                self.assertIn('测试', (capture.root/'wifi.txt').read_text(encoding='utf-8'))
                self.assertNotIn('GPU', (capture.root/'wifi.txt').read_text(encoding='utf-8'))
                self.assertIn('historical', (capture.root/'session.json').read_text())
            finally:
                capture.close()

    def test_split_input_status_enables_control_only_after_complete_device_record(self):
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                control = capture.screen_control
                capture.feed(b'GIULIA INPUT: available=1 touch=1 key')
                with self.assertRaises(ValueError):
                    control.handle({'action': 'control', 'enabled': True})
                capture.feed(b'board=1 buttons=1\n')
                control.handle({'action': 'control', 'enabled': True})
                self.assertTrue(capture.screen_store.info['settings']['control'])
                capture.feed(b'GIULIA INPUT: available=0 touch=0 keyboard=0 buttons=0\n')
                self.assertFalse(capture.screen_store.info['settings']['control'])
            finally:
                capture.close()

    def test_pointer_events_use_serial_tick_without_diagnostic_command_delay(self):
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                writes = []
                serial = SimpleNamespace(write=lambda data: writes.append(data) or len(data))
                clock = [100.0]
                with patch.object(terminal.time, 'monotonic', side_effect=lambda: clock[0]):
                    commands.accept('ping')
                    commands.tick(serial)
                    capture.feed(b'GIULIA INPUT: available=1 touch=1 keyboard=1 buttons=1\n')
                    capture.screen_control.handle({'action': 'control', 'enabled': True})
                    capture.screen_control.handle({'action': 'touch', 'phase': 'down', 'x': 1, 'y': 2})
                    capture.screen_control.handle({'action': 'touch', 'phase': 'up', 'x': 3, 'y': 4})
                    self.assertEqual(writes, [b'ping\n'])
                    clock[0] += .02
                    commands.tick(serial)
                    clock[0] += .02
                    commands.tick(serial)
                    self.assertEqual(writes, [b'ping\n', b'input.touch down 1 2\n', b'input.touch up 3 4\n'])
                    self.assertLess(clock[0], commands.next_send)
                    capture.screen_control.handle({'action': 'key', 'code': 'KeyA', 'pressed': True})
                    clock[0] += .02
                    with self.assertRaises(OSError):
                        commands.tick(SimpleNamespace(write=lambda _data: 0))
            finally:
                capture.close()

    def test_entering_shell_drops_queued_viewer_events_before_serial_transition(self):
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                capture.feed(b'GIULIA INPUT: available=1 touch=1 keyboard=1 buttons=1\n')
                capture.screen_control.handle({'action': 'control', 'enabled': True})
                capture.screen_control.handle({'action': 'key', 'code': 'KeyA', 'pressed': True})
                commands.accept('shell')
                with self.assertRaises(ValueError):
                    capture.screen_control.handle({'action': 'snapshot'})
                writes = []
                serial = SimpleNamespace(write=lambda data: writes.append(data) or len(data))
                commands.tick(serial)
                self.assertEqual(writes, [b'shell\n'])
                with terminal.stop_screen_session(serial, lambda: commands.screen_started, capture.screen_control):
                    pass
                self.assertEqual(writes, [b'shell\n'])
            finally:
                capture.close()

    def test_queue_polling_and_partial_writes(self):
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                with self.assertRaises(ValueError):
                    commands.accept('watch status 0')
                with self.assertRaises(ValueError):
                    commands.accept('watch replay 1')
                with self.assertRaises(ValueError):
                    commands.accept('watch wifi.start 1')
                with self.assertRaises(ValueError):
                    commands.accept('watch wifi.leave 1')
                with self.assertRaises(ValueError):
                    commands.accept('watch wifi.join 1')
                with self.assertRaises(ValueError):
                    commands.accept('watch reboot.fastboot 1')
                commands.accept('collect')
                with self.assertRaises(ValueError):
                    commands.accept('collect')
                writes = []
                fake = SimpleNamespace(write=lambda data: writes.append(data) or len(data))
                commands.tick(fake)
                self.assertEqual(writes, [b'features\n'])
                commands.next_send = 0
                with self.assertRaises(OSError):
                    commands.tick(SimpleNamespace(write=lambda data: 0))
            finally:
                capture.close()

    def test_control_characters_never_reach_terminal(self):
        self.assertEqual(terminal.safe_text('abc\x1b\x00\x9b\n'), 'abc\n')

    def test_register_validation_and_pcie_aperture(self):
        valid=('reg.map 0x60000000 0x4000', 'reg.maps', 'reg.read 0x60000000 32',
               'reg.write 0x60000000 32 0xffffffff', 'reg.rmw 0x60000000 32 3 2',
               'reg.dump 0x60000000 32 64','reg.unmap 15','shell','shell.size 120 40','wifi.status','wifi.start',
               'wifi.link','wifi.leave','wifi.join OpenNet','wifi.join HomeWiFi supersecret')
        for cmd in valid:self.assertEqual(terminal.wire_command(cmd),(cmd+'\n').encode())
        invalid=('reg.map 0x80000000 0x4000', 'reg.map 0x60000001 0x4000',
                 'reg.map 0x60000000 0x20000','reg.read 0x60000001 32',
                 'reg.read 0x60000000 128','reg.write 0x60000000 8 256',
                 'reg.write 0x60000000 64 0x10000000000000000',
                 'reg.rmw 0x60000000 32 1 2','reg.dump 0x60000000 32 65',
                 'reg.dump 0xfffffffffffffff8 64 2','reg.unmap 16',
                 'reg.read 0x60000000 32\nshell','reg.read 0x60000000 32;reboot',
                 'shell.size 0 24','shell.size 0x80 24',
                 'wifi.join','wifi.join HomeWiFi short','wifi.join HomeWiFi secret123 extra',
                 'wifi.join ' + 'A'*33, 'wifi.join HomeWiFi ' + 'p'*64)
        for cmd in invalid:
            with self.subTest(cmd=cmd),self.assertRaises(ValueError):terminal.wire_command(cmd)

    def test_wifi_join_passphrase_redacted_in_events(self):
        self.assertEqual(terminal.redact_command('wifi.join HomeWiFi supersecret'), 'wifi.join HomeWiFi <redacted>')
        self.assertEqual(terminal.redact_command('wifi.join OpenNet'), 'wifi.join OpenNet')
        self.assertEqual(terminal.redact_command('wifi.link'), 'wifi.link')
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                commands.accept('wifi.join HomeWiFi supersecret')
                writes = []
                commands.tick(SimpleNamespace(write=lambda data: writes.append(data) or len(data)))
                self.assertEqual(writes, [b'wifi.join HomeWiFi supersecret\n'])
                self.assertEqual(capture.events[-1]['sent'], 'wifi.join HomeWiFi <redacted>')
                self.assertNotIn('supersecret', str(capture.events))
            finally:
                capture.close()

    def test_screen_and_input_wire_commands_validate_device_bounds(self):
        valid = ('screen.configure 160 1', 'screen.configure 2780 30',
                 'input.status', 'input.release', 'input.keepalive',
                 'input.touch down 0 65535', 'input.touch move 65535 0',
                 'input.touch up 32768 32768', 'input.touch cancel 0 0',
                 'input.key 4 1 255', 'input.key 231 0 0',
                 'input.button home 1', 'input.button home 0',
                 'input.button back 1',
                 'input.button power 1', 'input.button volumeup 0',
                 'input.button volumedown 1')
        for command in valid:
            with self.subTest(command=command):
                self.assertEqual(terminal.wire_command(command), (command + '\n').encode('ascii'))
        invalid = ('screen.configure 159 1', 'screen.configure 2781 1',
                   'screen.configure 695 0', 'screen.configure 695 31',
                   'screen.configure 695.0 1', 'screen.configure 695 1 extra',
                   'input.touch tap 0 0', 'input.touch down -1 0',
                   'input.touch up 65536 0', 'input.touch move 0 0 1',
                   'input.key 3 1 0', 'input.key 232 1 0',
                   'input.key 4 2 0', 'input.key 4 1 256',
                   'input.key 4 1 -1', 'input.button unknown 1',
                   'input.button power 2', 'input.status now',
                   'input.release\nping', 'input.keepalive now')
        for command in invalid:
            with self.subTest(command=command), self.assertRaises(ValueError):
                terminal.wire_command(command)

    def test_raw_shell_markers_split_at_every_byte(self):
        raw=b'\x1b[32mroot# \xe4\xbd\xa0\xe5\xa5\xbd\x00\xff'
        payload=b'kernel log\n'+terminal.ShellWire.BEGIN+raw+terminal.ShellWire.END+b'log again\n'
        for split in range(len(payload)+1):
            wire=terminal.ShellWire()
            events=wire.feed(payload[:split])+wire.feed(payload[split:])
            self.assertEqual(b''.join(data for kind,data in events if kind=='raw'),raw)
            self.assertEqual(b''.join(data for kind,data in events if kind=='log'),b'kernel log\nlog again\n')
            self.assertEqual([kind for kind,_ in events if kind in ('begin','end')],['begin','end'])
            self.assertFalse(wire.active)
            self.assertFalse(wire.pending)

    def test_shell_prompt_is_not_delayed_waiting_for_newline(self):
        wire=terminal.ShellWire()
        wire.feed(wire.BEGIN)
        self.assertEqual(wire.feed(b'root# '),[('raw',b'root# ')])
        self.assertEqual(wire.feed(b'\r'),[])
        self.assertEqual(wire.feed(b'X'),[('raw',b'\rX')])

    def test_reboot_requires_exact_command_and_actual_reset_ack(self):
        for command in ('reboot.fastboot','reboot.status'):
            self.assertEqual(terminal.wire_command(command),(command+'\n').encode())
        for command in ('reboot.fastboot now','reboot.fastboot\nping','reboot.fastboot;ping'):
            with self.assertRaises(ValueError):terminal.wire_command(command)
        with tempfile.TemporaryDirectory() as directory:
            capture=terminal.Capture(Path(directory))
            try:
                commands=terminal.Commands(capture,'fake')
                commands.accept('reboot.fastboot')
                commands.tick(SimpleNamespace(write=lambda data:len(data)))
                self.assertTrue(commands.reboot_sent)
                with self.assertRaises(ValueError):commands.accept('wifi.start')
                capture.feed(b'GIULIA REBOOT: accepted target=fastboot\n')
                self.assertFalse(terminal.reboot_acknowledged(capture))
                capture.feed(b'GIULIA REBOOT: resetting target=fastboot disks=shutdown-complete\n')
                self.assertTrue(terminal.reboot_acknowledged(capture))
                self.assertFalse(terminal.reboot_failed(capture))
                capture.feed(b'GIULIA REBOOT: PSCI SYSTEM_RESET returned=-1\n')
                self.assertTrue(terminal.reboot_failed(capture))
            finally:capture.close()

    def test_fastboot_wait_matches_requested_device(self):
        times=iter([0,.1,.2,.6,.7,.8])
        runner=Mock(side_effect=[SimpleNamespace(returncode=0,stdout='other\tfastboot\n'),
                                SimpleNamespace(returncode=0,stdout='wanted\tfastboot\n')])
        self.assertEqual(terminal.wait_fastboot('wanted',2,runner,lambda:next(times),lambda _:None),0)
        self.assertEqual(runner.call_count,2)
        with self.assertRaises(TimeoutError):
            terminal.wait_fastboot('wanted',1,runner,iter([0,2]).__next__,lambda _:None)

    def test_reboot_serial_flow_requires_disconnect_without_reset_failure(self):
        ack=b'GIULIA REBOOT: resetting target=fastboot disks=shutdown-complete\n'
        failure=b'GIULIA REBOOT: PSCI SYSTEM_RESET returned=-1\n'

        class Disconnected(OSError):
            pass

        class Session:
            def __init__(self, scenario):
                self.scenario=scenario
                self.incoming=[]
                self.writes=[]
                self.closed=False

            def __enter__(self):return self
            def __exit__(self,*args):self.closed=True

            @property
            def in_waiting(self):
                if self.writes and not self.incoming and self.scenario=='disconnect':
                    raise Disconnected('device left USB CDC')
                return len(self.incoming[0]) if self.incoming else 0

            def read(self,size):
                return self.incoming.pop(0) if size else b''

            def write(self,data):
                self.writes.append(data)
                self.incoming.append(ack)
                if self.scenario=='psci-return':self.incoming.append(failure)
                return len(data)

        for scenario in ('psci-return','stays-online','disconnect'):
            with self.subTest(scenario=scenario),tempfile.TemporaryDirectory() as directory:
                session=Session(scenario)
                serial_module=SimpleNamespace(Serial=Mock(return_value=session),SerialException=Disconnected)
                args=SimpleNamespace(list=False,port='COM_FAKE',command='reboot.fastboot',
                                     output=directory,seconds=1)
                clock=[0.0]
                def advance(_seconds):clock[0]+=.25
                with patch.object(terminal.time,'monotonic',side_effect=lambda:clock[0]), \
                     patch.object(terminal.time,'sleep',side_effect=advance),patch('builtins.print'):
                    if scenario=='psci-return':
                        with self.assertRaisesRegex(OSError,'Kernel reset returned'):
                            terminal.run(args,serial_module,[])
                        self.assertLess(clock[0],args.seconds)
                    elif scenario=='stays-online':
                        with self.assertRaisesRegex(TimeoutError,'reset and disconnect'):
                            terminal.run(args,serial_module,[])
                    else:
                        self.assertEqual(terminal.run(args,serial_module,[]),0)
                self.assertEqual(session.writes,[b'reboot.fastboot\n'])
                self.assertTrue(session.closed)
                captured=b''.join(p.read_bytes() for p in Path(directory).rglob('device-*.log'))
                self.assertIn(ack,captured)
                if scenario=='psci-return':self.assertIn(failure,captured)

    def test_audio_adsp_spf_and_tone_commands_explicit_and_non_watchable(self):
        for cmd in ('audio.adsp.status', 'audio.adsp.start', 'audio.adsp.stop',
                    'audio.adsp.spf', 'audio.adsp.tone'):
            self.assertEqual(terminal.wire_command(cmd), (cmd + '\n').encode('ascii'))
            for bad in (cmd + ' now', cmd + ';ping', cmd + '\nping'):
                with self.assertRaises(ValueError):
                    terminal.wire_command(bad)
        with tempfile.TemporaryDirectory() as directory:
            capture = terminal.Capture(Path(directory))
            try:
                commands = terminal.Commands(capture, 'fake')
                for no_watch in ('audio.adsp.start', 'audio.adsp.stop',
                                 'audio.adsp.spf', 'audio.adsp.tone'):
                    with self.assertRaises(ValueError):
                        commands.accept(f'watch {no_watch} 2')
                commands.accept('all')
                for explicit in ('audio.adsp.start', 'audio.adsp.stop',
                                 'audio.adsp.spf', 'audio.adsp.tone'):
                    self.assertNotIn(explicit, commands.queue)
            finally:
                capture.close()


if __name__ == '__main__':
    unittest.main()
