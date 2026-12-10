'''Unit tests for opt-in Ace 5 iOS 16 rootfs performance, TTS, and localization profile.'''
import importlib.util
from pathlib import Path
import plistlib
import sys
import unittest

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
sys.path.insert(0, str(SCRIPTS))
from ios16_perf_compat import (
    ACCESSIBILITY, ACCESSIBILITY_PREFS, CRASHLOOP_AND_ABSENT_HW,
    DEMOTED_SCHEDULERS, GLOBAL_PREFERENCES, HEAVY_BACKGROUND_DAEMONS,
    JETSAM_PLISTS, PROTECTED_DAEMONS, TTS_AUDIOUNIT_EXTENSIONS,
    TTS_CRASHLOOP_DAEMONS, ZH_CN_GLOBAL_PREFS,
)
from ios16_root_layout import VERSION
from ios16_startup_compat import JOBS, LAUNCHD, MEDIA, VIRTUAL_AUDIO

spec = importlib.util.spec_from_file_location('ios16_userdata_rebuild', SCRIPTS / 'rebuild-ios16-userdata.py')
rebuild = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rebuild)

KONA_APPEX = '/System/Library/PrivateFrameworks/TextToSpeechKonaSupport.framework/PlugIns/KonaSynthesizer.appex'
SIRI_TTS_APPEX = '/System/Library/PrivateFrameworks/SiriTTSService.framework/PlugIns/SiriTTSSynthesizerAU.appex'
MACINTALK_APPEX = '/System/Library/PrivateFrameworks/MacinTalk.framework/PlugIns/MacinTalkAUSP.appex'
UNRELATED_AU_APPEX = '/System/Library/Frameworks/AudioToolbox.framework/PlugIns/KeepMeAudioUnit.appex'


class FakeRoot:
    def __init__(self, *, with_tts_extensions=True, existing_global_prefs=None):
        daemons = {
            **{job: {'Label': 'com.apple.CommCenter', 'KeepAlive': True} for job in JOBS},
            '/System/Library/LaunchDaemons/com.apple.bluetoothd.plist': {
                'Label': 'com.apple.bluetoothd', 'RunAtLoad': True, 'KeepAlive': True, 'LaunchEvents': {'a': 1},
            },
            '/System/Library/LaunchDaemons/com.apple.fairplayd.H2.plist': {
                'Label': 'com.apple.fairplayd.H2', 'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.accessibility.axassetsd.plist': {
                'Label': 'com.apple.accessibility.axassetsd', 'RunAtLoad': True, 'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.voiced.plist': {
                'Label': 'com.apple.voiced', 'RunAtLoad': True, 'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.siri.embeddedspeech.plist': {
                'Label': 'com.apple.siri.embeddedspeech', 'KeepAlive': True,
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
            '/System/Library/LaunchDaemons/com.apple.mediaserverd.plist': {
                'Label': 'com.apple.mediaserverd', 'RunAtLoad': True, 'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.audiomxd.plist': {
                'Label': 'com.apple.audiomxd', 'RunAtLoad': True, 'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.audio.AudioComponentRegistrar.plist': {
                'Label': 'com.apple.audio.AudioComponentRegistrar', 'RunAtLoad': True, 'KeepAlive': True,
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
                            'com.apple.backboardd': {'ActiveSoftMemoryLimit': 128, 'InactiveSoftMemoryLimit': 96},
                            'com.apple.lsd': {'ActiveSoftMemoryLimit': 16, 'InactiveHardMemoryLimit': 12},
                            'com.apple.containermanagerd': {'ActiveSoftMemoryLimit': 12},
                        }
                    }
                }
            }),
        }
        if with_tts_extensions:
            self.data[KONA_APPEX] = b'kona-appex'
            self.data[SIRI_TTS_APPEX] = b'siritts-appex'
            self.data[MACINTALK_APPEX] = b'macintalk-appex'
            self.data[UNRELATED_AU_APPEX] = b'keep-au-appex'
        if existing_global_prefs is not None:
            self.data[GLOBAL_PREFERENCES] = plistlib.dumps(existing_global_prefs, fmt=plistlib.FMT_BINARY)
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
        targets = (
            set(CRASHLOOP_AND_ABSENT_HW)
            | set(TTS_CRASHLOOP_DAEMONS)
            | set(HEAVY_BACKGROUND_DAEMONS)
            | set(DEMOTED_SCHEDULERS)
        )
        self.assertEqual(targets & PROTECTED_DAEMONS, set())
        for audio_core in (
            'com.apple.mediaserverd',
            'com.apple.audiomxd',
            'com.apple.audio.AudioComponentRegistrar',
        ):
            self.assertIn(audio_core, PROTECTED_DAEMONS)

    def test_perf_compat_throttles_crashloops_tts_and_preserves_core_audio(self):
        root = FakeRoot()
        report = rebuild.prepare_root(
            root, '20H392', startup_compat=True, migration_baseline=True,
            full_boot_log=False, skip_setup=True, perf_compat=True,
        )
        self.assertTrue(report['perf_compat'])
        self.assertNotIn('zh_cn', report)
        self.assertFalse(root.exists(GLOBAL_PREFERENCES))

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

        # Live-observed TTS/voice-asset triggers are throttled
        for tts_daemon in (
            'com.apple.accessibility.axassetsd',
            'com.apple.voiced',
            'com.apple.siri.embeddedspeech',
        ):
            job = jobs[f'/System/Library/LaunchDaemons/{tts_daemon}.plist']
            self.assertFalse(job['RunAtLoad'])
            self.assertNotIn('KeepAlive', job)
            self.assertEqual(job['ThrottleInterval'], 300)
            self.assertIn(tts_daemon, report['perf_compat_details']['throttled_tts_daemons'])

        # All 3 crashing TTS AudioUnit .appex extensions moved reversibly to PlugIns.disabled/
        for src in (KONA_APPEX, SIRI_TTS_APPEX, MACINTALK_APPEX):
            parent, _, name = src.rpartition('/')
            dst = f'{parent}.disabled/{name}'
            self.assertFalse(root.exists(src))
            self.assertTrue(root.exists(dst))
        self.assertEqual(len(report['perf_compat_details']['disabled_tts_extensions']), 3)
        # Unrelated AudioUnit extension and core audio daemons MUST remain untouched
        self.assertTrue(root.exists(UNRELATED_AU_APPEX))
        for core_daemon in (
            'com.apple.SpringBoard',
            'com.apple.wifid',
            'com.apple.mediaserverd',
            'com.apple.audiomxd',
            'com.apple.audio.AudioComponentRegistrar',
        ):
            self.assertTrue(jobs[f'/System/Library/LaunchDaemons/{core_daemon}.plist']['KeepAlive'])

        self.assertEqual(plistlib.loads(root.read(ACCESSIBILITY)), ACCESSIBILITY_PREFS)
        self.assertEqual(root.metadata[ACCESSIBILITY], (501, 0o600))
        jp = plistlib.loads(root.read(JETSAM_PLISTS[0]))
        ov = jp['Version4']['Daemon']['Override']
        self.assertEqual(ov['com.apple.SpringBoard']['ActiveSoftMemoryLimit'], 512)
        self.assertEqual(ov['com.apple.backboardd']['ActiveSoftMemoryLimit'], 256)
        self.assertEqual(ov['com.apple.backboardd']['InactiveSoftMemoryLimit'], 192)
        self.assertEqual(ov['com.apple.lsd']['ActiveSoftMemoryLimit'], 64)
        self.assertEqual(ov['com.apple.containermanagerd']['ActiveSoftMemoryLimit'], 32)

    def test_zh_cn_opt_in_locale_and_pinyin_keyboard_defaults(self):
        root = FakeRoot(existing_global_prefs={'NSAutomaticSpellingCorrectionEnabled': False})
        report = rebuild.prepare_root(
            root, '20H392', startup_compat=True, migration_baseline=True,
            full_boot_log=False, skip_setup=True, perf_compat=True, zh_cn=True,
        )
        self.assertTrue(report['perf_compat'])
        self.assertTrue(report['zh_cn'])
        self.assertTrue(root.exists(GLOBAL_PREFERENCES))
        self.assertEqual(root.metadata[GLOBAL_PREFERENCES], (501, 0o600))
        prefs = plistlib.loads(root.read(GLOBAL_PREFERENCES))
        # Unrelated existing keys are preserved
        self.assertFalse(prefs['NSAutomaticSpellingCorrectionEnabled'])
        self.assertEqual(prefs['AppleLanguages'], ['zh-Hans-CN', 'en-US'])
        self.assertEqual(prefs['AppleLocale'], 'zh_CN')
        self.assertEqual(
            prefs['AppleKeyboards'],
            [
                'zh_Hans-Pinyin@sw=Pinyin-Simplified;hw=Automatic',
                'en_US@sw=QWERTY;hw=Automatic',
                'emoji@sw=Emoji',
            ],
        )
        self.assertEqual(prefs['AppleKeyboardsExpanded'], 1)
        self.assertEqual(report['zh_cn_details']['preferences'], ZH_CN_GLOBAL_PREFS)
        self.assertIsNotNone(report['zh_cn_details']['before_sha256'])
        self.assertNotEqual(
            report['zh_cn_details']['before_sha256'],
            report['zh_cn_details']['after_sha256'],
        )

    def test_zh_cn_standalone_without_perf_compat(self):
        root = FakeRoot()
        report = rebuild.prepare_root(
            root, '20H392', startup_compat=False, migration_baseline=False,
            full_boot_log=False, skip_setup=False, perf_compat=False, zh_cn=True,
        )
        self.assertFalse(report['perf_compat'])
        self.assertTrue(report['zh_cn'])
        self.assertTrue(root.exists(GLOBAL_PREFERENCES))
        self.assertEqual(root.metadata[GLOBAL_PREFERENCES], (501, 0o600))
        self.assertEqual(plistlib.loads(root.read(GLOBAL_PREFERENCES)), ZH_CN_GLOBAL_PREFS)
        # Perf-compat targets remain untouched when only --zh-cn is requested
        self.assertFalse(root.exists(ACCESSIBILITY))
        self.assertTrue(root.exists(KONA_APPEX))
        jobs = plistlib.loads(root.read(LAUNCHD))['LaunchDaemons']
        self.assertTrue(jobs['/System/Library/LaunchDaemons/com.apple.bluetoothd.plist']['KeepAlive'])


if __name__ == '__main__':
    unittest.main()
