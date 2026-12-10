"""Verification tests for Wave 5C XNU Sandbox Extension Engine & Platform Terminal."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))


def _find_reference():
    env = os.environ.get('GIULIA_REFERENCE')
    if env and (Path(env) / 'xnu').is_dir():
        return Path(env)
    default = Path('/home/lzy/ace5-ios16/reference')
    if (default / 'xnu').is_dir():
        return default
    return None


class SandboxAndPlatformTerminalTests(unittest.TestCase):
    def test_sandbox_ext_source_ownership_and_boundaries(self):
        import importlib.util
        from ios16_sources import module_for, source_path
        self.assertEqual(module_for('giulia_sandbox_ext.h'), 'platform')
        self.assertTrue(source_path(ROOT, 'giulia_sandbox_ext.h').is_file())
        spec = importlib.util.spec_from_file_location('check_driver_modules',
                                                      ROOT / 'scripts/check-driver-modules.py')
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        self.assertGreater(mod.validate(ROOT), 140)

    def test_platform_terminal_read_only_and_leak_free_mappings(self):
        src = (ROOT / 'ios16/platform/GiuliaPlatformResources.cpp').read_text(encoding='utf-8')
        self.assertIn('extern "C" int giulia_platform_terminal(const char *cmd)', src)
        self.assertIn('#include "giulia_scm_pas_probe.h"', src)
        self.assertIn('gspp_validate_smem_span(GSPP_SMEM_PHYS, GSPP_SMEM_BYTES)', src)
        self.assertIn('gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep)', src)
        self.assertIn('gspp_inspect_smem_ro(GSPP_SMEM_PHYS, GSPP_SMEM_BYTES, &smemIo, &rep)', src)
        self.assertIn('gspp_inspect_ipcc_ro(&ipccIo, 0u, &rep)', src)
        self.assertIn('gspp_aarch64_mmio_read32', src)
        # Strictly read-only mappings and guaranteed symmetric OSSafeReleaseNULL cleanup.
        self.assertNotIn('kIODirectionInOut', src)
        self.assertNotIn('kIODirectionOut', src)
        self.assertEqual(src.count('IOMemoryDescriptor::withPhysicalAddress('), 3)
        self.assertEqual(src.count('->map(kIOMapReadOnly | kIOMapInhibitCache)'), 3)
        self.assertEqual(src.count('OSSafeReleaseNULL('), 6)
        for release_sym in ('smemMap', 'smemDesc', 'ipccMap', 'ipccDesc', 'hwlMap', 'hwlDesc'):
            self.assertIn(f'OSSafeReleaseNULL({release_sym})', src)

    def test_terminal_inc_handles_base_and_platform_profiles(self):
        inc = (ROOT / 'ios16/terminal/giulia_terminal.inc').read_text(encoding='utf-8')
        self.assertIn('#ifndef GIULIA_PLATFORM_INCLUDED', inc)
        self.assertIn('#define GIULIA_PLATFORM_INCLUDED 0', inc)
        self.assertIn('extern int giulia_platform_terminal(const char *cmd);', inc)
        self.assertIn('if(giulia_platform_terminal(cmd))return 1;', inc)
        self.assertIn('GIULIA TERM: platform=platform.pas.probe,platform.smem.status compiled=%u', inc)

    def test_sandbox_ext_host_c_suite_builds_and_passes(self):
        compiler = shutil.which('clang') or shutil.which('gcc')
        if not compiler:
            self.skipTest('No host C compiler available')
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / ('sandbox_ext_test.exe' if os.name == 'nt' else 'sandbox_ext_test')
            cmd = [compiler, '-std=c11', '-Wall', '-Wextra', '-Werror']
            if Path(compiler).stem.startswith('clang'):
                cmd.append('-Wshorten-64-to-32')
            cmd += ['-I', str(ROOT / 'ios16/platform'),
                    str(ROOT / 'tests/ios16_sandbox_ext.c'), '-o', str(binary)]
            subprocess.run(cmd, check=True)
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn('PASS: ios16_sandbox_ext', res.stdout)

    def test_prepare_profiles_base_gui_modem_and_full(self):
        ref = _find_reference()
        if ref is None:
            self.skipTest('Reference XNU checkout not available locally')

        cases = [
            ('base', [], False, False),
            ('gui_only', ['--gui'], True, False),
            ('gui_modem', ['--gui', '--modem'], True, True),
            ('gui_full', ['--gui', '--touch', '--wifi', '--gpu', '--audio',
                          '--dualboot-ios-root', 'guid'], True, True),
        ]
        for label, flags, expect_sandbox, expect_platform in cases:
            with self.subTest(profile=label), tempfile.TemporaryDirectory(prefix=f'wave5c-{label}-') as td:
                base = Path(td)
                work = base / 'work'
                out = base / 'out'
                subprocess.run(
                    [sys.executable, str(ROOT / 'scripts/prepare-ios16.py'),
                     '--reference', str(ref), '--work', str(work), '--out', str(out), *flags],
                    check=True, capture_output=True, text=True
                )
                # Verify terminal patch chain via tests/ios16_terminal_profile.py
                subprocess.run(
                    [sys.executable, str(ROOT / 'tests/ios16_terminal_profile.py'), str(out)],
                    check=True, capture_output=True, text=True
                )
                # Inspect applied vermeer_usb_debug.c for GIULIA_PLATFORM_INCLUDED
                usb_tree = base / 'usb_tree'
                subprocess.run(['git', 'init', '-q', str(usb_tree)], check=True)
                for p in sorted(out.glob('*.patch')):
                    subprocess.run(['git', '-C', str(usb_tree), 'apply', '--whitespace=nowarn',
                                    '--include=bsd/dev/vermeer_usb_debug.c', str(p)],
                                   check=True, capture_output=True)
                usb_src = (usb_tree / 'bsd/dev/vermeer_usb_debug.c').read_text(errors='surrogateescape')
                if expect_platform:
                    self.assertIn('#define GIULIA_PLATFORM_INCLUDED 1', usb_src)
                    self.assertTrue((out / '0088-giulia-platform-runtime.patch').is_file())
                    plat_patch = (out / '0088-giulia-platform-runtime.patch').read_text(errors='surrogateescape')
                    self.assertIn('giulia_platform_terminal', plat_patch)
                    self.assertIn('giulia_scm_pas_probe.h', plat_patch)
                else:
                    self.assertIn('#define GIULIA_PLATFORM_INCLUDED 0', usb_src)
                    self.assertNotIn('#define GIULIA_PLATFORM_INCLUDED 1', usb_src)
                    self.assertFalse((out / '0088-giulia-platform-runtime.patch').is_file())
                self.assertIn('platform.pas.probe platform.smem.status', usb_src)

                # Inspect 0094-giulia-sandbox-ext.patch application
                sb_patch = out / '0094-giulia-sandbox-ext.patch'
                self.assertEqual(sb_patch.is_file(), expect_sandbox)
                if expect_sandbox:
                    sb_tree = base / 'sb_tree'
                    subprocess.run(['git', 'init', '-q', str(sb_tree)], check=True)
                    for p in sorted(out.glob('*.patch')):
                        subprocess.run(['git', '-C', str(sb_tree), 'apply', '--whitespace=nowarn',
                                        '--include=bsd/kern/sweet_amfi.c',
                                        '--include=bsd/kern/giulia_sandbox_ext.h', str(p)],
                                       check=True, capture_output=True)
                    amfi_src = (sb_tree / 'bsd/kern/sweet_amfi.c').read_text(errors='surrogateescape')
                    self.assertTrue((sb_tree / 'bsd/kern/giulia_sandbox_ext.h').is_file())
                    self.assertIn('#include "giulia_sandbox_ext.h"', amfi_src)
                    self.assertIn('GSB_OP_EXTENSION_ISSUE', amfi_src)
                    self.assertIn('GSB_OP_EXTENSION_CONSUME', amfi_src)
                    self.assertIn('GSB_OP_EXTENSION_RELEASE', amfi_src)
                    self.assertIn('.mpo_proc_notify_exit = sweet_sandbox_proc_notify_exit', amfi_src)
                    self.assertIn('read_random(sb_seed, sizeof(sb_seed))', amfi_src)
                    # Verify every user pointer copy uses copyin/copyinstr/copyout
                    self.assertIn('copyin(arg, &uargs, sizeof(uargs))', amfi_src)
                    self.assertIn('copyinstr(', amfi_src)
                    self.assertIn('copyout(', amfi_src)
                    # Verify pure LF line endings
                    self.assertNotIn(b'\r\n', sb_patch.read_bytes())


if __name__ == '__main__':
    unittest.main()
