import importlib.util
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'scripts'))


def _load(name, relpath):
    spec = importlib.util.spec_from_file_location(name, ROOT/relpath)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


device = _load('gpu_device', 'scripts/check-ios16-gpu-device.py')
native = _load('native_gpu_device', 'scripts/check-native-gpu-device.py')


class GpuDeviceEvidence(unittest.TestCase):
    def setUp(self):
        self.status_m3 = ('GIULIA GPU: command=gpu.status stage=host-memory-prepared mode=3 '
                          'firmware_verified=1 host_prepared=1 reservations=8 table_pages=43 leaf_pages=17875\n')
        self.status_m1 = ('GIULIA GPU: command=gpu.status stage=host-memory-prepared mode=1 '
                          'firmware_verified=1 host_prepared=1 reservations=8 table_pages=43 leaf_pages=17875\n')
        self.stack_m3 = ('GIULIA GPU STACK: plan code=no-provider entered=3 blocked=power-lease '
                         'quarantine=0 device_writes=0\n')
        self.stack_m1 = ('GIULIA GPU STACK: plan code=policy entered=2 blocked=host-memory '
                         'quarantine=0 device_writes=0\n')
        self.table = ('GIULIA GPU HFI: table_iova=0x60010000 log_iova=0x60030000 '
                      'vrb_iova=0x60040000 cpu_cache=normal-nc pinned=0\n')
        self.queues = ''.join(f'GIULIA GPU HFI: queue={q} code=0 read=0 write=0\n' for q in range(17))
        self.dev = ('GIULIA GPU DEV: abi=1 gmu_root=0x981000000 gpu_root=0x981004000 '
                    'base=0x61000000 bytes=0x4000000 cache_base=0x800000 pinned=0\n')
        self.valid_m3 = self.status_m3 + self.table + self.queues + self.stack_m3
        self.valid_m1 = self.status_m1 + self.stack_m1

    def test_preparation_never_proves_execution_mode3(self):
        report = device.evaluate(self.valid_m3, mode=3)
        self.assertTrue(report['passed'])
        self.assertEqual(report['mode'], 3)
        self.assertIn('expected_owned_buffer_layout', report['checks'])
        self.assertIn('all_17_queues_empty_and_valid', report['checks'])
        self.assertIn('expected_stack_plan', report['checks'])
        for key in ('stock_gmu_execution_verified', 'hfi_handshake_verified',
                    'gpu_submission_verified', 'metal_verified'):
            self.assertFalse(report[key])

    def test_mode1_checks_status_and_stack_without_hfi_queues(self):
        report = device.evaluate(self.valid_m1, mode=1)
        self.assertTrue(report['passed'])
        self.assertEqual(report['mode'], 1)
        self.assertNotIn('expected_owned_buffer_layout', report['checks'])
        self.assertNotIn('all_17_queues_empty_and_valid', report['checks'])
        self.assertTrue(report['checks']['expected_running_service'])
        self.assertTrue(report['checks']['expected_stack_plan'])
        self.assertFalse(device.evaluate(self.status_m1, mode=1)['passed'])
        self.assertFalse(device.evaluate(self.valid_m3, mode=1)['passed'])
        self.assertFalse(device.evaluate(self.valid_m1.replace('device_writes=0', 'device_writes=1'), mode=1)['passed'])
        self.assertFalse(device.evaluate(self.valid_m1.replace('quarantine=0', 'quarantine=1'), mode=1)['passed'])

    def test_incomplete_stale_corrupt_busy_or_panicked_capture_fails(self):
        for text in ('', self.status_m3, self.status_m3 + self.table + self.queues,
                     self.valid_m3 + self.status_m3, self.valid_m3 + self.queues,
                     self.valid_m3.replace('table_pages=43 leaf_pages=17875', 'table_pages=6 leaf_pages=139'),
                     self.valid_m3.replace('reservations=8', 'reservations=5'),
                     self.valid_m3.replace('queue=16', 'queue=15'),
                     self.valid_m3.replace('code=0', 'code=4', 1),
                     self.valid_m3.replace('write=0', 'write=4', 1),
                     self.valid_m3.replace('pinned=0', 'pinned=1'),
                     self.valid_m3.replace('device_writes=0', 'device_writes=1'),
                     self.valid_m3 + 'panic(cpu 0 caller 0xffff): test\n'):
            with self.subTest(text=text):
                self.assertFalse(device.evaluate(text, mode=3)['passed'])

    def test_native_device_mode1_and_mode3(self):
        rep_m3 = native.evaluate(self.status_m3 + self.table + self.queues + self.dev, mode=3)
        self.assertTrue(rep_m3['passed'])
        self.assertEqual(rep_m3['mode'], 3)
        self.assertTrue(rep_m3['checks']['independent_native_tables'])
        self.assertTrue(rep_m3['checks']['all_17_queues_empty_and_valid'])

        rep_m1 = native.evaluate(self.status_m1 + self.dev, mode=1)
        self.assertTrue(rep_m1['passed'])
        self.assertEqual(rep_m1['mode'], 1)
        self.assertNotIn('all_17_queues_empty_and_valid', rep_m1['checks'])
        self.assertTrue(rep_m1['checks']['independent_native_tables'])

        # Reject missing gpu.dev, aliased roots, unaligned roots, stale page counts, or wrong mode
        self.assertFalse(native.evaluate(self.status_m1, mode=1)['passed'])
        self.assertFalse(native.evaluate(self.status_m1 + self.dev.replace('0x981004000', '0x981000000'), mode=1)['passed'])
        self.assertFalse(native.evaluate(self.status_m1 + self.dev.replace('0x981004000', '0x981001000'), mode=1)['passed'])
        self.assertFalse(native.evaluate(
            (self.status_m3 + self.table + self.queues + self.dev).replace('table_pages=43 leaf_pages=17875', 'table_pages=40 leaf_pages=17547'),
            mode=3)['passed'])
        self.assertFalse(native.evaluate(self.status_m1 + self.dev, mode=3)['passed'])


if __name__ == '__main__':
    unittest.main()
