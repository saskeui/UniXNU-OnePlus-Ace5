"""Unit tests for Wave 8C SM8650 ADSP PAS 36+1 terminal, payload, and C/C++ contracts."""
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / 'scripts'
if str(SCRIPTS) not in sys.path:
    sys.path.insert(0, str(SCRIPTS))

import debug_terminal as terminal
from ios16_terminal import terminal_sources
import test_audio_pack as pack_fixtures


def _make_stub_kernel(pack=None, *, include_audio=True, include_adsp=True):
    """Build a minimal valid ARM64 Mach-O satisfying make-ios16-payload checks."""
    append_pack = runpy.run_path(str(SCRIPTS / 'embed-audio-firmware.py'))['append_pack']
    data = bytearray(0x8000)
    struct.pack_into('<8I', data, 0, 0xfeedfacf, 0x100000c, 0, 2, 1, 152, 0, 0)
    struct.pack_into('<II16sQQQQiiII', data, 32, 0x19, 152, b'__TEXT',
                     0xfffffe0007004000, 0x8000, 0, 0x8000, 5, 5, 1, 0)
    struct.pack_into('<16s16sQQIIIIIIII', data, 104, b'__text', b'__TEXT',
                     0xfffffe0007008000, 0x4000, 0x4000, 14, 0, 0, 0, 0, 0, 0)
    markers = bytearray(
        b'GIULIA SHELL: /dev/giulia-debug ready;\0'
        b'unentitled_ios_sim_launch\0'
        b'sweetfb_hz\0'
    )
    if include_audio:
        markers += (
            b'GIULIA AUDIO: compiled runtime disabled;\0'
            b'GIULIA AUDIO: firmware pack mapped read-only and digest verified\0'
        )
    if include_adsp:
        markers += b'GIULIA AUDIO ADSP:\0'
    if pack is not None:
        markers += hashlib.sha256(pack).digest()
    data[0x4000:0x4000 + len(markers)] = markers
    raw = bytes(data)
    audio_fw = None
    if pack is not None:
        raw, audio_fw = append_pack(raw, pack, hashlib.sha256(pack).digest())
    return raw, audio_fw


def _make_stub_adt():
    def node(name, props=(), children=()):
        items = [('name', name.encode() + b'\0'), *props]
        body = bytearray(struct.pack('<II', len(items), len(children)))
        for key, val in items:
            body += key.encode().ljust(32, b'\0') + struct.pack('<I', len(val)) + val
            body += bytes((-len(val)) % 4)
        for ch in children:
            body += ch
        return bytes(body)

    chosen = node('chosen', [
        ('dram-base', bytes(8)),
        ('dram-size', bytes(8)),
        ('darwinboot-memory-size', struct.pack('<Q', 0x40000000)),
    ], [node('memory-map')])
    return node('device-tree', [], [chosen])


class AudioAdspPasTests(unittest.TestCase):
    def test_terminal_wire_commands_and_watch_gates(self):
        for cmd in ('audio.adsp.status', 'audio.adsp.start', 'audio.adsp.stop',
                    'audio.adsp.spf', 'audio.adsp.tone'):
            self.assertEqual(terminal.wire_command(cmd), (cmd + '\n').encode('ascii'))
            for bad in (cmd + ' now', cmd + ';ping', cmd + '\nping'):
                with self.subTest(bad=bad), self.assertRaises(ValueError):
                    terminal.wire_command(bad)
        with tempfile.TemporaryDirectory() as td:
            capture = terminal.Capture(Path(td))
            try:
                cmds = terminal.Commands(capture, 'fake')
                # Read-only status can be watched; mutating ADSP/tone commands MUST NOT be watched.
                self.assertEqual(cmds.accept('watch audio.adsp.status 2'), 'Polling enabled.')
                for no_watch in ('audio.adsp.start', 'audio.adsp.stop',
                                 'audio.adsp.spf', 'audio.adsp.tone'):
                    with self.subTest(no_watch=no_watch), self.assertRaises(ValueError):
                        cmds.accept(f'watch {no_watch} 2')
                cmds.watch = None
                cmds.accept('all')
                self.assertFalse(any(c.startswith('audio.') for c in cmds.queue))
                capture.feed(b'GIULIA AUDIO ADSP: stage=idle rc=0 opt_in=0 writes=0\n'
                             b'GIULIA AUDIO ADSP SPF: rc=0 glink=1 spf=1 spf_st=1\n'
                             b'GIULIA AUDIO ADSP TONE: rc=0 step=0 frames=72000 bufs=75/75\n')
                self.assertEqual(len(capture.filtered('audio')), 3)
            finally:
                capture.close()

    def test_terminal_sources_include_adsp_commands_with_and_without_audio(self):
        with tempfile.TemporaryDirectory() as td:
            usb = Path(td) / 'usb.c'
            blk = Path(td) / 'blk.c'
            usb.write_text('placeholder', encoding='utf-8')
            for audio_en in (False, True):
                with self.subTest(audio=audio_en):
                    edits = []
                    terminal_sources(usb, blk, lambda *e: edits.append(e), gui=True, audio=audio_en)
                    src = next(new for _, old, new in edits if old == 'static void command_line(void)')
                    for cmd in ('audio.adsp.status', 'audio.adsp.start', 'audio.adsp.stop',
                                'audio.adsp.spf', 'audio.adsp.tone'):
                        self.assertIn(cmd, src)
                    help_str = next(new for _, old, new in edits if old == 'commands help status ping replay')
                    if audio_en:
                        self.assertIn('audio.adsp.status audio.adsp.start audio.adsp.stop audio.adsp.spf audio.adsp.tone', help_str)
                    else:
                        self.assertNotIn('audio.adsp.start', help_str)
                        self.assertNotIn('audio.adsp.tone', help_str)

    def test_payload_and_verify_with_and_without_audio_prepare_and_audio_adsp(self):
        if not (shutil.which('mformat') and shutil.which('mcopy')):
            self.skipTest('mtools (mformat/mcopy) required for full FAT payload verification')
        case = pack_fixtures.AudioPack('test_deterministic_wire_format_and_bss')
        case.setUp()
        self.addCleanup(case.doCleanups)
        pack = case.build()
        pin_text = pack_fixtures.packer.pin_header(pack)
        adt = _make_stub_adt()

        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            adt_path = base / 'kernel.adt'
            adt_path.write_bytes(adt)
            root_path = base / 'root.json'
            root_path.write_text(json.dumps({
                'bytes': 16 * 1024 ** 3,
                'block_size': 4096,
                'hfs_finder_id': '0123456789abcdef',
                'sha256': 'a' * 64,
            }), encoding='utf-8')

            def run_make_and_verify(label, kernel_bytes, kernel_meta, extra_args):
                kpath = base / f'{label}.macho'
                kpath.write_bytes(kernel_bytes)
                meta = dict(kernel_meta,
                            output_sha256=hashlib.sha256(kernel_bytes).hexdigest(),
                            boot_args_bytes=736)
                kpath.with_suffix('.json').write_text(json.dumps(meta), encoding='utf-8')
                out = base / f'out-{label}'
                argv = [
                    'make-ios16-payload.py',
                    '--kernel', str(kpath),
                    '--adt', str(adt_path),
                    '--root-report', str(root_path),
                    '--out', str(out),
                    *extra_args,
                ]
                orig_read_text = Path.read_text
                def patched_read(self_p, *a, **kw):
                    if self_p.name == 'giulia_audio_firmware_pin.h':
                        return pin_text
                    return orig_read_text(self_p, *a, **kw)
                import ios16_platform
                with mock.patch.object(Path, 'read_text', patched_read), \
                     mock.patch.object(ios16_platform, 'check_platform', return_value={'gui': True}), \
                     mock.patch.object(sys, 'argv', argv):
                    runpy.run_path(str(SCRIPTS / 'make-ios16-payload.py'), run_name='__main__')
                # Also run verify-payload.py against the generated FAT32 payload!
                with mock.patch.object(Path, 'read_text', patched_read), \
                     mock.patch.object(ios16_platform, 'check_platform', return_value={'gui': True}), \
                     mock.patch.object(sys, 'argv', ['verify-payload.py', str(out)]):
                    runpy.run_path(str(SCRIPTS / 'verify-payload.py'), run_name='__main__')
                return json.loads((out / 'payload.json').read_text(encoding='utf-8'))

            # Case 1: audio-compiled kernel WITHOUT __AUDIO_FW and WITHOUT --audio-prepare (daily/wifi/gpu)
            k_no_fw, _ = _make_stub_kernel(None, include_audio=True, include_adsp=True)
            rep1 = run_make_and_verify('no-prepare', k_no_fw, {'audio_runtime_included': True}, ['--debug-terminal'])
            self.assertNotIn('audio_prepare', rep1)
            self.assertNotIn('audio_adsp', rep1)
            self.assertNotIn('giulia_audio=1', rep1['root_kernel_args'])
            self.assertNotIn('giulia_audio_adsp=1', rep1['root_kernel_args'])

            # Case 2: embedded __AUDIO_FW WITH --audio-prepare, WITHOUT --audio-adsp (writes=0 default!)
            k_fw, fw_meta = _make_stub_kernel(pack, include_audio=True, include_adsp=True)
            rep2 = run_make_and_verify('prepare-only', k_fw,
                                       {'audio_runtime_included': True, 'audio_firmware': fw_meta},
                                       ['--debug-terminal', '--audio-prepare'])
            self.assertTrue(rep2['audio_prepare'])
            self.assertNotIn('audio_adsp', rep2)
            self.assertIn('giulia_audio=1', rep2['root_kernel_args'])
            self.assertNotIn('giulia_audio_adsp=1', rep2['root_kernel_args'])

            # Case 3: embedded __AUDIO_FW WITH --audio-prepare --debug-terminal --audio-adsp
            rep3 = run_make_and_verify('adsp-optin', k_fw,
                                       {'audio_runtime_included': True, 'audio_firmware': fw_meta},
                                       ['--debug-terminal', '--audio-prepare', '--audio-adsp'])
            self.assertTrue(rep3['audio_prepare'])
            self.assertTrue(rep3['audio_adsp'])
            self.assertIn('giulia_audio=1', rep3['root_kernel_args'])
            self.assertIn('giulia_audio_adsp=1', rep3['root_kernel_args'])

            # Case 4: --audio-adsp without --audio-prepare or without --debug-terminal MUST fail!
            with self.assertRaisesRegex(ValueError, '--audio-adsp requires'):
                run_make_and_verify('bad-no-prepare', k_no_fw, {'audio_runtime_included': True},
                                    ['--debug-terminal', '--audio-adsp'])
            with self.assertRaisesRegex(ValueError, '--audio-adsp requires'):
                run_make_and_verify('bad-no-debug', k_fw,
                                    {'audio_runtime_included': True, 'audio_firmware': fw_meta},
                                    ['--audio-prepare', '--audio-adsp'])

    def test_c11_and_cpp14_adsp_pas_host_suite(self):
        cc = os.environ.get('CC') or shutil.which('clang') or shutil.which('cc')
        if not cc:
            self.skipTest('Clang/C compiler required for C11 ADSP PAS host tests')
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / ('adsp-pas.exe' if os.name == 'nt' else 'adsp-pas')
            flags = [cc, '-std=c11', '-Wall', '-Wextra', '-Werror']
            if 'clang' in Path(cc).name.lower():
                flags += ['-Wshorten-64-to-32', '-fsanitize=address,undefined', '-fno-sanitize-recover=all']
            res = subprocess.run(flags + [str(ROOT / 'tests/ios16_audio_adsp_pas.c'), '-o', str(binary)],
                                 capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn('SM8650 ADSP PAS 36+1', run.stdout)


if __name__ == '__main__':
    unittest.main()
