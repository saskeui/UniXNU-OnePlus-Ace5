"""Verify 8-CPU SM8650 ADT, SMP platform matching, and payload perf/SMP CLI options."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from ios16_platform import check_platform, read_nodes

REF = Path('/home/lzy/ace5-ios16/reference')


def synthetic_kernel(smp=True, cpufreq=True, cpufreq_gov=True, gui=True):
    # Minimal Mach-O arm64 header + kernel personality & marker strings for offline payload tests.
    header = struct.pack('<3I', 0xfeedfacf, 0x100000c, 0) + b'\x00' * 52
    parts = [
        b"{ 'IOClass' = SweetPlatformExpert; 'IOProviderClass' = IOPlatformExpertDevice; 'IONameMatch' = 'oneplus,giulia'; }",
        b"{ 'IOClass' = SweetCPU; 'IOProviderClass' = IOPlatformDevice; 'IONameMatch' = 'qcom,kryo'; }",
        b'unentitled_ios_sim_launch\x00',
        b'sweetsample\x00',
        b'GIULIA SHELL: /dev/giulia-debug ready;',
    ]
    if gui:
        parts += [
            b'IOMobileFramebufferUserClient',
            b'IOCoreSurfaceRoot',
            b'SWEET HID: touch registered',
            b'GIULIA KEYS: observer polling active',
            b'GiuliaDisplayPowerSleep',
        ]
    if not smp:
        parts.append(b'SWEET CPU: only single-CPU bring-up is supported')
    if cpufreq:
        parts.append(b'GIULIA CPUFREQ:')
        if cpufreq_gov:
            parts.append(b'GIULIA POWER:')
    return header + b'\n'.join(parts) + b'\n'


@unittest.skipUnless((REF / 'tools/mkvermeeradt.py').is_file(), 'reference checkout not present')
class PerfAndSMPOptions(unittest.TestCase):
    def test_eight_cpu_sm8650_adt_and_platform_checks(self):
        with tempfile.TemporaryDirectory() as td:
            adt_path = Path(td) / 'giulia.adt'
            subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-adt.py'),
                            '--reference', str(REF), '--out', str(adt_path)],
                           check=True, capture_output=True)
            blob = adt_path.read_bytes()
        nodes = read_nodes(blob)
        cpu_paths = sorted(p for p in nodes if p.startswith('/device-tree/cpus/'))
        self.assertEqual(cpu_paths, [f'/device-tree/cpus/cpu{i}' for i in range(8)])
        for i, path in enumerate(cpu_paths):
            props = nodes[path]
            self.assertEqual(struct.unpack('<I', props['reg'])[0], i * 0x100)
            self.assertEqual(struct.unpack('<I', props['cpu-id'])[0], i)
            self.assertEqual(props['compatible'], b'qcom,kryo\0ARM,v8\0')
            self.assertEqual(props['state'], b'running\0' if i == 0 else b'stopped\0')
        match = check_platform(blob, synthetic_kernel(gui=False))
        self.assertEqual(match['cpu_match'], 'qcom,kryo')

        # Reject an SMP ADT with two running CPUs.
        sys.path.insert(0, str(REF / 'tools'))
        import adt
        tree, _ = adt.parse(blob)
        cpus_node = next(n for n in tree.children if n.name == 'cpus')
        cpus_node.children[1].props = [
            (k, f, b'running\0' if k == 'state' else v)
            for k, f, v in cpus_node.children[1].props
        ]
        bad_blob = adt.serialize(tree)
        with self.assertRaisesRegex(ValueError, 'state=running'):
            check_platform(bad_blob, synthetic_kernel(gui=False))

    def test_payload_perf_smp_flags_and_verifier(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            adt_path = d / 'giulia.adt'
            subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-adt.py'),
                            '--reference', str(REF), '--out', str(adt_path)],
                           check=True, capture_output=True)
            kernel = d / 'kernel.macho'
            data = synthetic_kernel(smp=True, cpufreq=True, gui=False)
            kernel.write_bytes(data)
            kernel.with_suffix('.json').write_text(json.dumps({
                'output_sha256': hashlib.sha256(data).hexdigest(),
                'boot_args_bytes': 736,
            }))
            root_report = d / 'root.json'
            root_report.write_text(json.dumps({
                'sha256': '0' * 64,
                'hfs_finder_id': '0123456789abcdef',
                'bytes': 16 * 1024**3,
                'block_size': 4096,
            }))

            # 1. Default payload stays 100% backward compatible (cpus=1, no cpufreq, no quiet_tracers)
            out_default = d / 'pay-default'
            subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-payload.py'),
                            '--kernel', str(kernel), '--adt', str(adt_path),
                            '--root-report', str(root_report), '--default-root',
                            '--out', str(out_default)], check=True, capture_output=True)
            rep_def = json.loads((out_default / 'payload.json').read_text())
            self.assertIn('cpus=1', rep_def['kernel_args'])
            self.assertNotIn('giulia_cpufreq=', rep_def['kernel_args'])
            self.assertNotIn('sweetiolog=-', rep_def['root_kernel_args'])
            self.assertNotIn('cpus', rep_def)
            subprocess.run([sys.executable, str(ROOT / 'scripts/verify-payload.py'),
                            str(out_default)], check=True, capture_output=True)

            # 2. SMP + EPSS + quiet tracers + custom 120 Hz fb-hz + --no-keys
            out_smp = d / 'pay-smp'
            subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-payload.py'),
                            '--kernel', str(kernel), '--adt', str(adt_path),
                            '--root-report', str(root_report), '--default-root',
                            '--cpus', '8', '--fb-hz', '120', '--cpufreq', '2',
                            '--no-keys', '--quiet-tracers', '--out', str(out_smp)],
                           check=True, capture_output=True)
            rep_smp = json.loads((out_smp / 'payload.json').read_text())
            self.assertIn('cpus=8', rep_smp['kernel_args'])
            self.assertIn('giulia_cpufreq=2', rep_smp['kernel_args'])
            self.assertIn('sweetiolog=- sweetnull=- sweetsample=-', rep_smp['root_kernel_args'])
            self.assertIn('giulia_keys=0', rep_smp['root_kernel_args'])
            self.assertEqual(rep_smp['cpus'], 8)
            self.assertEqual(rep_smp['cpufreq'], 2)
            self.assertEqual(rep_smp['fb_hz'], 120)
            self.assertFalse(rep_smp['physical_keys_worker'])
            self.assertTrue(rep_smp['quiet_tracers'])
            subprocess.run([sys.executable, str(ROOT / 'scripts/verify-payload.py'),
                            str(out_smp)], check=True, capture_output=True)

            # 3. Wave 2 Dynamic EPSS/TSENS governor (--cpufreq 3) accepted & verified
            out_gov = d / 'pay-gov'
            subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-payload.py'),
                            '--kernel', str(kernel), '--adt', str(adt_path),
                            '--root-report', str(root_report), '--default-root',
                            '--cpus', '8', '--cpufreq', '3', '--quiet-tracers',
                            '--out', str(out_gov)], check=True, capture_output=True)
            rep_gov = json.loads((out_gov / 'payload.json').read_text())
            self.assertIn('giulia_cpufreq=3', rep_gov['kernel_args'])
            self.assertIn('giulia_cpufreq=3', rep_gov['root_kernel_args'])
            self.assertEqual(rep_gov['cpufreq'], 3)
            subprocess.run([sys.executable, str(ROOT / 'scripts/verify-payload.py'),
                            str(out_gov)], check=True, capture_output=True)

            # 4. --cpufreq 3 rejected when kernel lacks GIULIA POWER: governor marker
            old_kernel = d / 'kernel-old.macho'
            old_data = synthetic_kernel(smp=True, cpufreq=True, cpufreq_gov=False, gui=False)
            old_kernel.write_bytes(old_data)
            old_kernel.with_suffix('.json').write_text(json.dumps({
                'output_sha256': hashlib.sha256(old_data).hexdigest(),
                'boot_args_bytes': 736,
            }))
            missing_gov = subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-payload.py'),
                                          '--kernel', str(old_kernel), '--adt', str(adt_path),
                                          '--cpufreq', '3', '--out', str(d / 'pay-old-gov')],
                                         capture_output=True)
            self.assertNotEqual(missing_gov.returncode, 0)

            # 5. Conflict check: --quiet-tracers + --trace-services rejected
            conflict = subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-payload.py'),
                                       '--kernel', str(kernel), '--adt', str(adt_path),
                                       '--root-report', str(root_report),
                                       '--quiet-tracers', '--trace-services',
                                       '--out', str(d / 'pay-bad')], capture_output=True)
            self.assertNotEqual(conflict.returncode, 0)


class Wave2PowerPatchAndCLI(unittest.TestCase):
    def test_make_payload_cpufreq_cli_accepts_0_to_3_and_rejects_4(self):
        help_res = subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-payload.py'), '--help'],
                                  check=True, capture_output=True, text=True)
        self.assertIn('{0,1,2,3}', help_res.stdout)
        bad = subprocess.run([sys.executable, str(ROOT / 'scripts/make-ios16-payload.py'),
                              '--kernel', 'k', '--adt', 'a', '--out', 'o', '--cpufreq', '4'],
                             capture_output=True, text=True)
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn('invalid choice', bad.stderr)

    def test_emit_cpufreq_patch_base_and_gui_staging(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location('prepare_ios16', ROOT / 'scripts/prepare-ios16.py')
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        for has_gui in (False, True):
            with self.subTest(has_gui=has_gui), tempfile.TemporaryDirectory() as td:
                profile = Path(td)
                mod.emit_cpufreq_patch(profile, ROOT, has_gui=has_gui)
                patch = (profile / '0092-giulia-cpufreq.patch').read_text(encoding='utf-8')
                self.assertIn('b/bsd/dev/giulia_platform_thermal.h', patch)
                self.assertIn('b/bsd/dev/giulia_platform_cpufreq.h', patch)
                self.assertIn('b/bsd/dev/giulia_platform_cpufreq.c', patch)
                self.assertIn(f'+#define GIULIA_HAS_DISPLAY_POWER {1 if has_gui else 0}', patch)
                self.assertIn('+#include <sys/sysctl.h>', patch)
                self.assertIn('+SYSCTL_PROC(_hw, OID_AUTO, giulia_cpu_profile,', patch)
                self.assertIn('+int giulia_cpufreq_set_profile(unsigned profile)', patch)
                self.assertIn('+unsigned giulia_cpufreq_get_profile(void)', patch)
                self.assertIn('+int giulia_power_terminal(const char *cmd)', patch)
                # Ensure no floating-point types sneak into kernel sources (-mgeneral-regs-only).
                import re
                for rel in ('ios16/platform/giulia_platform_thermal.h',
                            'ios16/platform/giulia_platform_cpufreq.h',
                            'ios16/platform/giulia_platform_cpufreq.c'):
                    src = (ROOT / rel).read_text(encoding='utf-8')
                    code = re.sub(r'/\*.*?\*/|//[^\n]*', '', src, flags=re.S)
                    self.assertNotRegex(code, r'\b(float|double)\b')
                    self.assertNotIn('%f', code)


if __name__ == '__main__':
    unittest.main()
