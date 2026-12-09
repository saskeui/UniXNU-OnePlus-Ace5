'''Unit tests for opt-in Ace 5 iOS 16 rootfs performance compatibility profile.'''
import importlib.util
from pathlib import Path
import plistlib
import sys
import unittest

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
sys.path.insert(0, str(SCRIPTS))
from ios16_perf_compat import (
    ACCESSIBILITY, ACCESSIBILITY_PREFS, CRASHLOOP_AND_ABSENT_HW,
    DEMOTED_SCHEDULERS, HEAVY_BACKGROUND_DAEMONS, JETSAM_PLISTS,
    PROTECTED_DAEMONS,
)
from ios16_root_layout import VERSION
from ios16_startup_compat import JOBS, LAUNCHD, MEDIA, VIRTUAL_AUDIO

spec = importlib.util.spec_from_file_location('ios16_userdata_rebuild', SCRIPTS / 'rebuild-ios16-userdata.py')
rebuild = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rebuild)


class FakeRoot:
    def __init__(self):
        daemons = {
            **{job: {'Label': 'com.apple.CommCenter', 'KeepAlive': True} for job in JOBS},
            '/System/Library/LaunchDaemons/com.apple.bluetoothd.plist': {
                'Label': 'com.apple.bluetoothd', 'RunAtLoad': True, 'KeepAlive': True, 'LaunchEvents': {'a': 1},
            },
            '/System/Library/LaunchDaemons/com.apple.fairplayd.H2.plist': {
                'Label': 'com.apple.fairplayd.H2', 'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.assistantd.plist': {
                'Label': 'com.apple.assistantd', 'RunAtLoad': True, 'LaunchEvents': {'b': 1},
            },
            '/System/Library/LaunchDaemons/com.apple.chronod.plist': {
                'Label': 'com.apple.chronod', 'KeepAlive': True, 'LaunchEvents': {'c': 1},
            },
            '/System/Library/LaunchDaemons/com.apple.SpringBoard.plist': {
                'Label': 'com.apple.SpringBoard', 'RunAtLoad': True, 'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.wifid.plist': {
                'Label': 'com.apple.wifid', 'RunAtLoad': True, 'KeepAlive': True,
            },
        }
        self.data = {
            VERSION: plistlib.dumps({'ProductBuildVersion': '20H392', 'ProductVersion': '16.7.16'}),
            VIRTUAL_AUDIO: b'audio',
            LAUNCHD: plistlib.dumps({'LaunchDaemons': daemons}),
            JETSAM_PLISTS[0]: plistlib.dumps({
                'Version4': {
                    'Daemon': {
                        'Override': {
                            'com.apple.SpringBoard': {'ActiveSoftMemoryLimit': 330, 'InactiveSoftMemoryLimit': 260},
                            'com.apple.lsd': {'ActiveSoftMemoryLimit': 16, 'InactiveHardMemoryLimit': 12},
                            'com.apple.containermanagerd': {'ActiveSoftMemoryLimit': 12},
                        }
                    }
                }
            }),
        }
        for variant in ('D22', 'D221', 'Default'):
            self.data[MEDIA.format(variant)] = plistlib.dumps({'StartWirelessDisplayServer': True})
        self.metadata = {}

    def read(self, path):
        return self.data[path]

    def exists(self, path):
        return path in self.data

    def directory(self, path, uid):
        self.data.setdefault(path, b'')

    def write(self, path, data, uid=0, mode=0o644):
        self.data[path] = data
        self.metadata[path] = (uid, mode)

    def move(self, src, dst):
        self.data[dst] = self.data.pop(src)


class PerfCompatTests(unittest.TestCase):
    def test_no_overlap_with_protected_daemons(self):
        targets = set(CRASHLOOP_AND_ABSENT_HW) | set(HEAVY_BACKGROUND_DAEMONS) | set(DEMOTED_SCHEDULERS)
        self.assertEqual(targets & PROTECTED_DAEMONS, set())

    def test_perf_compat_throttles_crashloops_and_preserves_core(self):
        root = FakeRoot()
        report = rebuild.prepare_root(
            root, '20H392', startup_compat=True, migration_baseline=True,
            full_boot_log=False, skip_setup=True, perf_compat=True,
        )
        self.assertTrue(report['perf_compat'])
        jobs = plistlib.loads(root.read(LAUNCHD))['LaunchDaemons']
        bt = jobs['/System/Library/LaunchDaemons/com.apple.bluetoothd.plist']
        self.assertFalse(bt['RunAtLoad'])
        self.assertNotIn('KeepAlive', bt)
        self.assertNotIn('LaunchEvents', bt)
        self.assertEqual(bt['ThrottleInterval'], 300)
        fp = jobs['/System/Library/LaunchDaemons/com.apple.fairplayd.H2.plist']
        self.assertFalse(fp['RunAtLoad'])
        self.assertNotIn('KeepAlive', fp)
        chrono = jobs['/System/Library/LaunchDaemons/com.apple.chronod.plist']
        self.assertEqual(chrono['ProcessType'], 'Background')
        self.assertEqual(chrono['ThrottleInterval'], 60)
        sb = jobs['/System/Library/LaunchDaemons/com.apple.SpringBoard.plist']
        self.assertTrue(sb['KeepAlive'])
        wifi = jobs['/System/Library/LaunchDaemons/com.apple.wifid.plist']
        self.assertTrue(wifi['KeepAlive'])
        self.assertEqual(plistlib.loads(root.read(ACCESSIBILITY)), ACCESSIBILITY_PREFS)
        self.assertEqual(root.metadata[ACCESSIBILITY], (501, 0o600))
        jp = plistlib.loads(root.read(JETSAM_PLISTS[0]))
        ov = jp['Version4']['Daemon']['Override']
        self.assertEqual(ov['com.apple.SpringBoard']['ActiveSoftMemoryLimit'], 512)
        self.assertEqual(ov['com.apple.lsd']['ActiveSoftMemoryLimit'], 64)
        self.assertEqual(ov['com.apple.containermanagerd']['ActiveSoftMemoryLimit'], 32)


if __name__ == '__main__':
    unittest.main()
