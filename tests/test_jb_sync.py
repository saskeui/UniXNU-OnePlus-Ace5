import base64
import hashlib
import io
import json
from pathlib import Path
import re
import shlex
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import giulia_jb_sync as jb_sync


def make_signed_arm64_macho(filetype=jb_sync.MH_EXECUTE, platform=jb_sync.PLATFORM_IOS,
                            cputype=jb_sync.CPU_TYPE_ARM64, cpusubtype=0,
                            signed=True, payload_padding=0):
    """Build a minimal valid (or deliberately malformed) 64-bit ARM64 Mach-O fixture."""
    payload = b'GIULIA_FIXTURE_BODY_' + (b'\xaa' * payload_padding)
    if signed:
        cd = bytearray(44)
        struct.pack_into('>II', cd, 0, jb_sync.CSMAGIC_CODEDIRECTORY, len(cd))
        cd[37] = 2  # SHA-256 CodeDirectory hash type
        signature = struct.pack('>IIIII', jb_sync.CSMAGIC_EMBEDDED_SIGNATURE, 64, 1, 0, 20) + cd
        ncmds = 2
        sizeofcmds = 40
        header_and_cmds = (
            struct.pack('<8I', 0xfeedfacf, cputype, cpusubtype, filetype, ncmds, sizeofcmds, 0, 0)
            + struct.pack('<6I', jb_sync.LC_BUILD_VERSION, 24, platform, 0x100000, 0x100000, 0)
            + struct.pack('<4I', jb_sync.LC_CODE_SIGNATURE, 16, 32 + sizeofcmds + len(payload), len(signature))
        )
        return header_and_cmds + payload + signature
    ncmds = 1
    sizeofcmds = 24
    return (
        struct.pack('<8I', 0xfeedfacf, cputype, cpusubtype, filetype, ncmds, sizeofcmds, 0, 0)
        + struct.pack('<6I', jb_sync.LC_BUILD_VERSION, 24, platform, 0x100000, 0x100000, 0)
        + payload
    )


def populate_8_binaries(directory, large_first=False):
    """Create all 8 expected signed ARM64 binaries in directory and return bytes map."""
    data_map = {}
    for idx, (name, _target, ftype, _mode) in enumerate(jb_sync.JB_BINARIES):
        # Include >12 KiB on first binary when requested to exercise multi-chunk base64.
        pad = (15000 if (large_first and idx == 0) else 64 + idx * 17)
        blob = make_signed_arm64_macho(filetype=ftype, payload_padding=pad)
        (directory / name).write_bytes(blob)
        data_map[name] = blob
    return data_map


def extract_installer_payloads(script_text):
    """Decode base64 heredoc chunks per target path from an emitted POSIX sh script."""
    targets = {}
    current_target = None
    lines = script_text.splitlines()
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith('giulia_install_begin '):
            current_target = shlex.split(line)[1]
            targets[current_target] = bytearray()
            i += 1
            continue
        m_chunk = re.match(r"^giulia_decode_b64 <<'(__GIULIA_B64_[^']+__)' >> \"\$_giulia_tmp\"$", line)
        if m_chunk:
            marker = m_chunk.group(1)
            i += 1
            b64_lines = []
            while i < len(lines) and lines[i] != marker:
                b64_lines.append(lines[i])
                i += 1
            assert i < len(lines), f'Unterminated heredoc {marker}'
            decoded = base64.b64decode(''.join(b64_lines), validate=True)
            targets[current_target].extend(decoded)
        i += 1
    return {k: bytes(v) for k, v in targets.items()}


SAMPLE_SMOKE_LOG = """\
root# giulia-ctl status
\x1b[0mgiulia-ctl status:\r
  machine     = iPhone15,2\r
  darwin      = 22.6.0 (build 20G81)\r
  cpus        = 8/8 active\r
  memory      = 12288 MiB (12884901888 bytes)\r
  uptime      = 421 s\r
  cpu_profile = 1 (balanced)\r
giulia-ctl services:\r
  GiuliaPlatformResources  ONLINE\r
  GiuliaDisplay            ONLINE\r
  GiuliaTouch              ONLINE\r
  GiuliaGPU                ONLINE\r
  GiuliaAudio              ONLINE\r
  GiuliaBluetooth          absent\r
  GiuliaWifi               ONLINE\r
summary: 6/7 Giulia IOKit services online\r
root# giulia-gpu-cli info
giulia-gpu-cli info:
  abi_version = 1
  chip_id     = 0x43050a01
  gpu_id      = 750
  rev_id      = 0x00000002 (a750v2)
  gmem_base   = 0x000000000c000000
  gmem_size   = 0x00300000 (3145728 bytes)
  va_start    = 0x0000000100000000
  va_size     = 0x0000000100000000
  max_freq_hz = 900000000
  ring_ready  = 1
  timestamp   = 0x0000000000123456 (1193046 ticks)
  fence_abi   = 1
  max_bos     = 1024
  max_ibs     = 16
  page_size   = 16384
root# giulia-vpu-cli info
giulia-vpu-cli info:
  abi_version     = 1
  hw_version      = 0x33000000
  caps_flags      = 0x0000003f (h264=1 hevc=1 nv12=1 p010=1 smmu=1 pas=1)
  max_resolution  = 3840x2160
  sessions        = 0/16
  fw_version      = iris-v3.3-2026
root# giulia-audio-cli info
giulia-audio-cli: abi=1 rate=48000 ch=2 bits=16 period=480 ring=4800 shm=65536 max_gain=100% gain=50% mask=3 automute=500ms flags=0x3[ADSP SPF ] smmu_cb=2 smmu_fsr=0x0 played=19200 underruns=0 last_err=0
"""


class FakeSerial:
    """In-memory USB CDC-ACM serial stub for testing PTY shell streaming."""

    def __init__(self, responses):
        self._rx = bytearray()
        self.tx = bytearray()
        self._responses = list(responses)

    @property
    def in_waiting(self):
        return len(self._rx)

    def write(self, data):
        self.tx.extend(data)
        if data == b'shell\n' and self._responses:
            self._rx.extend(self._responses.pop(0))
        elif data == b'\nexit\n' and self._responses:
            self._rx.extend(self._responses.pop(0))
        return len(data)

    def read(self, n):
        chunk = bytes(self._rx[:n])
        del self._rx[:n]
        return chunk


class TestGiuliaJbSync(unittest.TestCase):
    def test_valid_and_invalid_macho_detection(self):
        valid_exec = make_signed_arm64_macho(filetype=jb_sync.MH_EXECUTE)
        meta_exec = jb_sync.validate_arm64_macho(valid_exec, expected_filetype=jb_sync.MH_EXECUTE, name='giulia-ctl')
        self.assertEqual(meta_exec['macho_magic'], '0xcffaedfe')
        self.assertEqual(meta_exec['cputype'], '0x100000c')
        self.assertEqual(meta_exec['filetype'], 'MH_EXECUTE')
        self.assertEqual(len(meta_exec['cdhashes']), 1)

        valid_dylib = make_signed_arm64_macho(filetype=jb_sync.MH_DYLIB)
        meta_dylib = jb_sync.validate_arm64_macho(valid_dylib, expected_filetype=jb_sync.MH_DYLIB, name='libgiulia-vt.dylib')
        self.assertEqual(meta_dylib['filetype'], 'MH_DYLIB')

        bad_cases = [
            b'not-a-macho',
            b'\xca\xfe\xba\xbe' + b'\x00' * 64,
            make_signed_arm64_macho(cputype=0x1000007),  # x86_64
            make_signed_arm64_macho(cpusubtype=2),       # arm64e
            make_signed_arm64_macho(platform=1),         # macOS
            make_signed_arm64_macho(signed=False),       # unsigned
            make_signed_arm64_macho(filetype=jb_sync.MH_DYLIB),  # wrong filetype when MH_EXECUTE expected
        ]
        for bad in bad_cases:
            with self.assertRaises(ValueError):
                jb_sync.validate_arm64_macho(bad, expected_filetype=jb_sync.MH_EXECUTE)

    def test_stage_plan_and_deterministic_installer_roundtrip(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / 'build'
            src.mkdir()
            binaries = populate_8_binaries(src, large_first=True)

            plan1 = jb_sync.build_stage_plan(src)
            plan2 = jb_sync.build_stage_plan(src)
            self.assertEqual(plan1, plan2)
            self.assertEqual(plan1['verified_count'], 8)

            target_map = {b['name']: (b['target_path'], b['mode'], b['sha256']) for b in plan1['binaries']}
            self.assertEqual(target_map['giulia-debugd'][0], '/var/jb/usr/local/bin/giulia-debugd')
            self.assertEqual(target_map['libgiulia-vt.dylib'][0], '/var/jb/usr/local/lib/libgiulia-vt.dylib')
            self.assertEqual(target_map['libgiulia-gpu.dylib'][0], '/var/jb/usr/local/lib/libgiulia-gpu.dylib')
            for name, (_target, mode, digest) in target_map.items():
                self.assertEqual(mode, '0755')
                self.assertEqual(digest, hashlib.sha256(binaries[name]).hexdigest())

            out_sh1 = Path(tmp) / 'install1.sh'
            out_sh2 = Path(tmp) / 'install2.sh'
            with patch('sys.stdout', io.StringIO()):
                self.assertEqual(jb_sync.main(['emit-installer', '--src', str(src), '--out', str(out_sh1)]), 0)
                self.assertEqual(jb_sync.main(['emit-installer', '--src', str(src), '--out', str(out_sh2)]), 0)

            raw1 = out_sh1.read_bytes()
            raw2 = out_sh2.read_bytes()
            self.assertEqual(raw1, raw2)
            self.assertNotIn(b'\r\n', raw1)

            text = raw1.decode('utf-8')
            self.assertTrue(text.startswith('#!/bin/sh\nset -eu\n'))
            self.assertIn('mv -f "$_giulia_tmp" "$_target"', text)
            self.assertIn('chmod "$_mode" "$_giulia_tmp"', text)
            self.assertIn("giulia_install_finish /var/jb/usr/local/bin/giulia-debugd", text)
            self.assertIn('__GIULIA_B64_0_1__', text)  # multi-chunk split exercised

            decoded_map = extract_installer_payloads(text)
            self.assertEqual(len(decoded_map), 8)
            for name, target_path, _ftype, _mode in jb_sync.JB_BINARIES:
                self.assertEqual(decoded_map[target_path], binaries[name])

    def test_stage_plan_rejects_missing_binary_and_bad_sha256sums(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            binaries = populate_8_binaries(src)
            (src / 'giulia-vpu-cli').unlink()
            with self.assertRaises(ValueError):
                jb_sync.build_stage_plan(src)

            (src / 'giulia-vpu-cli').write_bytes(binaries['giulia-vpu-cli'])
            (src / 'SHA256SUMS.txt').write_text(('0' * 64) + '  out-userland/giulia-ctl\n', encoding='utf-8')
            with self.assertRaises(ValueError):
                jb_sync.build_stage_plan(src)

    def test_emit_mobile_push_and_path_traversal_rejection(self):
        with tempfile.TemporaryDirectory() as tmp:
            payload_file = Path(tmp) / 'sample.bin'
            payload_bytes = b'\x00\x01\x02giulia-mobile-sync\xff' * 100
            payload_file.write_bytes(payload_bytes)
            out_sh = Path(tmp) / 'push.sh'

            with patch('sys.stdout', io.StringIO()):
                rc = jb_sync.main([
                    'emit-mobile-push',
                    '--file', str(payload_file),
                    '--dest', '/private/var/mobile/Media/sample.bin',
                    '--out', str(out_sh),
                ])
            self.assertEqual(rc, 0)
            decoded = extract_installer_payloads(out_sh.read_text(encoding='utf-8'))
            self.assertEqual(decoded['/private/var/mobile/Media/sample.bin'], payload_bytes)

            with patch('sys.stdout', io.StringIO()):
                rc_jb = jb_sync.main([
                    'emit-mobile-push',
                    '--file', str(payload_file),
                    '--dest', '/var/jb/tmp/sample.bin',
                    '--out', str(out_sh),
                ])
            self.assertEqual(rc_jb, 0)

            rejected_paths = [
                '/System/Library/CoreServices/SystemVersion.plist',
                '/usr/local/bin/evil',
                '/etc/passwd',
                '/private/etc/hosts',
                '/private/var/mobile/../../etc/passwd',
                '/private/var/mobile/Media/../evil.bin',
                '/var/jb/../etc/passwd',
                '/private/var/mobile',
                '/private/var/mobile/',
                '/var/jb',
                '/var/jb/',
                '/var/mobile/foo.bin',
                'relative/path.bin',
                '/private/var/mobile//double.bin',
                '/private/var/mobile/./dot.bin',
                '/private/var/mobile/bad\\slash.bin',
            ]
            for bad_dest in rejected_paths:
                with self.assertRaises(ValueError, msg=f'Should reject {bad_dest}'):
                    jb_sync.validate_remote_path(bad_dest)
                self.assertEqual(
                    jb_sync.main([
                        'emit-mobile-push',
                        '--file', str(payload_file),
                        '--dest', bad_dest,
                        '--out', str(out_sh),
                    ]),
                    1,
                )

    def test_parse_smoke_healthy_and_failing_reports(self):
        with tempfile.TemporaryDirectory() as tmp:
            log_ok = Path(tmp) / 'smoke_ok.log'
            log_ok.write_text(SAMPLE_SMOKE_LOG, encoding='utf-8')
            buf = io.StringIO()
            with patch('sys.stdout', buf):
                rc = jb_sync.main(['parse-smoke', str(log_ok), '--strict'])
            self.assertEqual(rc, 0)
            report = json.loads(buf.getvalue())
            self.assertTrue(report['healthy'])
            self.assertEqual(report['summary']['components_ok'], 4)
            self.assertEqual(report['summary']['errors'], [])

            ctl = report['components']['ctl']
            self.assertEqual(ctl['machine'], 'iPhone15,2')
            self.assertEqual(ctl['cpus_active'], 8)
            self.assertEqual(ctl['memory_mib'], 12288)
            self.assertEqual(ctl['cpu_profile_name'], 'balanced')
            self.assertEqual(ctl['services']['GiuliaGPU'], 'ONLINE')
            self.assertEqual(ctl['services']['GiuliaBluetooth'], 'absent')
            self.assertEqual(ctl['services_online'], 6)

            gpu = report['components']['gpu']
            self.assertEqual(gpu['fields']['chip_id'], '0x43050a01')
            self.assertEqual(gpu['fields']['rev_name'], 'a750v2')
            self.assertEqual(gpu['fields']['ring_ready'], 1)

            vpu = report['components']['vpu']
            self.assertEqual(vpu['fields']['max_width'], 3840)
            self.assertEqual(vpu['fields']['max_height'], 2160)
            self.assertTrue(vpu['fields']['caps']['hevc'])
            self.assertEqual(vpu['fields']['fw_version'], 'iris-v3.3-2026')

            audio = report['components']['audio']
            self.assertEqual(audio['fields']['rate'], 48000)
            self.assertEqual(audio['fields']['flags'], ['ADSP', 'SPF'])
            self.assertEqual(audio['fields']['last_error'], 0)

            log_bad = Path(tmp) / 'smoke_bad.log'
            log_bad.write_text(
                'FAIL: GiuliaGPU service not found\n'
                'FAIL: IOServiceOpen(GiuliaVPU) kr=0xe00002c7\n',
                encoding='utf-8',
            )
            buf_bad = io.StringIO()
            with patch('sys.stdout', buf_bad):
                rc_default = jb_sync.main(['parse-smoke', str(log_bad)])
            self.assertEqual(rc_default, 0)
            bad_report = json.loads(buf_bad.getvalue())
            self.assertFalse(bad_report['healthy'])
            self.assertEqual(bad_report['summary']['components_ok'], 0)
            self.assertEqual(len(bad_report['summary']['errors']), 2)
            with patch('sys.stdout', io.StringIO()):
                self.assertEqual(jb_sync.main(['parse-smoke', str(log_bad), '--strict']), 1)

    def test_pty_send_framing(self):
        fake = FakeSerial([
            jb_sync.SHELL_BEGIN + b'root# ',
            b'OK: /var/jb/usr/local/bin/giulia-ctl\r\n' + jb_sync.SHELL_END,
        ])
        out = jb_sync.send_script_over_pty(fake, 'echo hi\n', timeout=2.0, sleep=lambda _s: None)
        self.assertIn('OK: /var/jb/usr/local/bin/giulia-ctl', out)
        self.assertTrue(fake.tx.startswith(b'shell\n'))
        self.assertIn(b'echo hi\n', fake.tx)
        self.assertTrue(fake.tx.endswith(b'\nexit\n'))


if __name__ == '__main__':
    unittest.main()
