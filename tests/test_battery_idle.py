"""Validate Wave 4A battery telemetry, idle standby power, patch staging, and kernel hygiene."""
import importlib.util
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))

WAVE4A_KERNEL_FILES = (
    'ios16/platform/giulia_battery.h',
    'ios16/platform/GiuliaBatteryPowerSource.cpp',
    'ios16/platform/giulia_idle_power.h',
    'ios16/platform/giulia_platform_cpufreq.h',
    'ios16/platform/giulia_platform_cpufreq.c',
)


def strip_comments(src: str) -> str:
    return re.sub(r'/\*.*?\*/|//[^\n]*', '', src, flags=re.S)


class Wave4ABatteryIdleTests(unittest.TestCase):
    def test_module_boundaries_pass(self):
        spec = importlib.util.spec_from_file_location('check_driver_modules', ROOT / 'scripts/check-driver-modules.py')
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        self.assertGreater(mod.validate(ROOT), 140)

    def test_zero_floating_point_and_optin_pmic_writer_gating(self):
        for rel in WAVE4A_KERNEL_FILES:
            code = strip_comments((ROOT / rel).read_text(encoding='utf-8'))
            self.assertNotRegex(code, r'\b(float|double)\b', rel)
            self.assertNotIn('%f', code, rel)

        # Default battery path MUST stay strictly read-only (writes=0): opt-in oneshot defaults to 0
        # and every SPMI writer transaction is strictly EE0-ownership + writer_poisoned gated.
        bat_h = strip_comments((ROOT / 'ios16/platform/giulia_battery.h').read_text(encoding='utf-8'))
        bat_cpp = strip_comments((ROOT / 'ios16/platform/GiuliaBatteryPowerSource.cpp').read_text(encoding='utf-8'))
        self.assertIn('int oneshot_en = 0;', bat_cpp)
        self.assertIn('giulia_battery_adc_oneshot', bat_cpp)
        self.assertIn('fAdcOneshotEnabled ? &wio : NULL', bat_cpp)
        self.assertIn('gbat_spmi_verify_ee0(io, ch)', bat_h)
        self.assertIn('s->adc_diag.writer_poisoned', bat_h)

    def test_gunyah_non_writeback_mmio_inline_asm(self):
        for rel in ('ios16/platform/GiuliaBatteryPowerSource.cpp', 'ios16/platform/giulia_platform_cpufreq.c'):
            src = (ROOT / rel).read_text(encoding='utf-8')
            self.assertIn('ldr %w0, [%1]', src, rel)
            self.assertIn('str %w0, [%1]', src, rel)

    def test_emit_cpufreq_and_battery_patches(self):
        spec = importlib.util.spec_from_file_location('prepare_ios16', ROOT / 'scripts/prepare-ios16.py')
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        for has_gui in (False, True):
            with self.subTest(has_gui=has_gui), tempfile.TemporaryDirectory() as td:
                profile = Path(td)
                mod.emit_cpufreq_patch(profile, ROOT, has_gui=has_gui)
                mod.emit_battery_patch(profile, ROOT)

                cpufreq_patch = (profile / '0092-giulia-cpufreq.patch').read_text(encoding='utf-8')
                self.assertIn('b/bsd/dev/giulia_idle_power.h', cpufreq_patch)
                self.assertIn('b/bsd/dev/giulia_platform_cpufreq.h', cpufreq_patch)
                self.assertIn('b/bsd/dev/giulia_platform_cpufreq.c', cpufreq_patch)
                self.assertIn(f'+#define GIULIA_HAS_DISPLAY_POWER {1 if has_gui else 0}', cpufreq_patch)
                self.assertNotIn('#include <stdint.h>', cpufreq_patch)
                self.assertNotIn('#include <stddef.h>', cpufreq_patch)

                bat_patch = (profile / '0093-giulia-battery.patch').read_text(encoding='utf-8')
                self.assertIn('b/iokit/Kernel/arm/giulia_battery.h', bat_patch)
                self.assertIn('b/iokit/Kernel/arm/GiuliaBatteryPowerSource.cpp', bat_patch)
                self.assertIn('+iokit/Kernel/arm/GiuliaBatteryPowerSource.cpp', bat_patch)
                self.assertIn("'IOClass'         = GiuliaBatteryPowerSource;", bat_patch)
                self.assertIn("'IOProviderClass' = IOResources;", bat_patch)
                self.assertIn("'IOMatchCategory' = GiuliaBatteryPowerSource;", bat_patch)
                self.assertNotIn('#include <stdint.h>', bat_patch)
                self.assertNotIn('#include <stddef.h>', bat_patch)

    def test_display_power_state_callback_hook_present(self):
        inc = (ROOT / 'ios16/display/giulia_display_power.inc').read_text(encoding='utf-8')
        hdr = (ROOT / 'ios16/common/giulia_input_provider.h').read_text(encoding='utf-8')
        self.assertIn('giulia_display_register_power_state', inc)
        self.assertIn('giulia_display_register_power_state', hdr)
        self.assertIn('giulia_power_on_display_state', hdr)


if __name__ == '__main__':
    unittest.main()
