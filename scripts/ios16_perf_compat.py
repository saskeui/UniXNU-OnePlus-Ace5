'''Opt-in performance, TTS crash-loop mitigation, and localization profile for OnePlus Ace 5 iOS 16 rootfs.

Silences confirmed absent-hardware crash-loops (bluetoothd, fairplayd.H2,
driverkitd) and the 3 live-observed TTS AudioUnit crash-loop extensions
(KonaSynthesizer, SiriTTSSynthesizer/SiriTTSSynthesizerAU, MacinTalkAUSP)
without disturbing core audio daemons (mediaserverd, audiomxd,
AudioComponentRegistrar), throttles heavy offline AI/telemetry/Watch/NFC/cloud
background daemons in /System/Library/xpc/launchd.plist, enables Reduce Motion
+ Reduce Transparency to ease CPU software compositing, adjusts D22 Jetsam
limits for 4-6 GiB RAM configurations, and optionally seeds Simplified Chinese
(zh-Hans-CN / zh_CN) + Pinyin keyboard defaults in .GlobalPreferences.plist.

Never disables core UI/system/audio daemons and never touches activation or DRM code.
'''
import hashlib
from pathlib import Path
import plistlib
from ios16_root_layout import VERSION

LAUNCHD = '/System/Library/xpc/launchd.plist'
ACCESSIBILITY = '/private/var/mobile/Library/Preferences/com.apple.Accessibility.plist'
GLOBAL_PREFERENCES = '/private/var/mobile/Library/Preferences/.GlobalPreferences.plist'
JETSAM_PLISTS = (
    '/System/Library/LaunchDaemons/com.apple.jetsamproperties.D22.plist',
    '/System/Library/LaunchDaemons/com.apple.jetsamproperties.D221.plist',
)

PROTECTED_DAEMONS = frozenset({
    'com.apple.SpringBoard', 'com.apple.backboardd', 'com.apple.runningboardd',
    'com.apple.cfprefsd.xpc.daemon', 'com.apple.notifyd', 'com.apple.distnoted.xpc.daemon',
    'com.apple.lsd', 'com.apple.containermanagerd', 'com.apple.keybagd',
    'com.apple.usermanagerd', 'com.apple.securityd', 'com.apple.amfid', 'com.apple.tccd',
    'com.apple.UserEventAgent-System', 'com.apple.logd', 'com.apple.logd_helper',
    'com.apple.configd', 'com.apple.powerd', 'com.apple.sleepd', 'com.apple.timed',
    'com.apple.mobile.lockdown', 'com.apple.mobileactivationd',
    'com.apple.MobileGestaltHelper', 'com.apple.fseventsd', 'com.apple.mediaserverd',
    'com.apple.audiomxd', 'com.apple.audio.AudioComponentRegistrar',
    'com.apple.kbd', 'com.apple.pkd', 'com.apple.iconservicesagent',
    'com.apple.accountsd', 'com.apple.sharingd', 'com.apple.mDNSResponder',
    'com.apple.wifid', 'com.apple.assetsd', 'com.apple.PosterBoard',
    'com.apple.StatusKitAgent',
})

CRASHLOOP_AND_ABSENT_HW = (
    'com.apple.bluetoothd',
    'com.apple.bluetoothuserd',
    'com.apple.cloudpaird',
    'com.apple.BTServer.le',
    'com.apple.fairplayd.H2',
    'com.apple.driverkitd',
    'com.apple.nfcd',
    'com.apple.seld',
    'com.apple.seserviced',
    'com.apple.passd',
    'com.apple.financed',
    'com.apple.WirelessRadioManager',
    'com.apple.telephonyutilities.callservicesd',
    'com.apple.carkitd',
    'com.apple.accessoryupdaterd',
    'com.apple.nanoregistryd',
    'com.apple.nanoprefsyncd',
    'com.apple.wcd',
)

# Live-observed TTS/speech synthesis background triggers and launchd jobs.
# Core audio (mediaserverd, audiomxd, AudioComponentRegistrar) stays untouched.
TTS_CRASHLOOP_DAEMONS = (
    'com.apple.accessibility.axassetsd',
    'com.apple.voiced',
    'com.apple.siri.embeddedspeech',
    'com.apple.speech.speechsynthesisd',
    'com.apple.TextToSpeech.SpeechAssetDownloadService',
    'com.apple.TextToSpeech.KonaSynthesizer',
    'com.apple.SiriTTSService.SiriTTSSynthesizerAU',
    'com.apple.SiriTTS.SiriTTSSynthesizer',
    'com.apple.speech.MacinTalkAUSP',
)

# Exact iOS 16 AudioUnit-speech .appex bundles observed SIGABRT crash-looping
# in triplets (KonaSynthesizer, SiriTTSSynthesiz*, MacinTalkAUSP). Moved
# reversibly into sibling *.disabled/ folders so pkd/AudioComponentRegistrar
# stop spawning them while keeping AudioComponentRegistrar and audio intact.
TTS_AUDIOUNIT_BUNDLES = frozenset({
    'KonaSynthesizer.appex',
    'MacinTalkAUSP.appex',
    'SiriTTSSynthesizer.appex',
    'SiriTTSSynthesizerAU.appex',
})

TTS_AUDIOUNIT_EXTENSIONS = (
    ('/System/Library/PrivateFrameworks/TextToSpeechKonaSupport.framework/PlugIns', 'KonaSynthesizer.appex'),
    ('/System/Library/PrivateFrameworks/MacinTalk.framework/PlugIns', 'MacinTalkAUSP.appex'),
    ('/System/Library/PrivateFrameworks/SiriTTSService.framework/PlugIns', 'SiriTTSSynthesizerAU.appex'),
    ('/System/Library/PrivateFrameworks/SiriTTSService.framework/PlugIns', 'SiriTTSSynthesizer.appex'),
    ('/System/Library/PrivateFrameworks/SiriTTS.framework/PlugIns', 'SiriTTSSynthesizerAU.appex'),
    ('/System/Library/PrivateFrameworks/SiriTTS.framework/PlugIns', 'SiriTTSSynthesizer.appex'),
    ('/System/Library/PrivateFrameworks/TextToSpeech.framework/PlugIns', 'SiriTTSSynthesizerAU.appex'),
    ('/System/Library/PrivateFrameworks/TextToSpeech.framework/PlugIns', 'SiriTTSSynthesizer.appex'),
    ('/System/Library/PrivateFrameworks/TextToSpeechBundleSupport.framework/PlugIns', 'SiriTTSSynthesizerAU.appex'),
    ('/System/Library/PrivateFrameworks/TextToSpeechBundleSupport.framework/PlugIns', 'SiriTTSSynthesizer.appex'),
    ('/System/Library/PrivateFrameworks/VoiceServices.framework/PlugIns', 'SiriTTSSynthesizerAU.appex'),
    ('/System/Library/ExtensionKit/Extensions', 'KonaSynthesizer.appex'),
    ('/System/Library/ExtensionKit/Extensions', 'MacinTalkAUSP.appex'),
    ('/System/Library/ExtensionKit/Extensions', 'SiriTTSSynthesizerAU.appex'),
    ('/System/Library/ExtensionKit/Extensions', 'SiriTTSSynthesizer.appex'),
)

HEAVY_BACKGROUND_DAEMONS = (
    'com.apple.assistantd',
    'com.apple.assistant_service',
    'com.apple.siriknowledged',
    'com.apple.siriactionsd',
    'com.apple.sirittsd',
    'com.apple.corespeechd',
    'com.apple.duetexpertd',
    'com.apple.coreduetd',
    'com.apple.suggestd',
    'com.apple.contextstored',
    'com.apple.biomed',
    'com.apple.PerfPowerServicesExtended',
    'com.apple.analyticsd',
    'com.apple.awdd',
    'com.apple.aggregated',
    'com.apple.osanalytics.osanalyticshelper',
    'com.apple.diagnosticextensionsd',
    'com.apple.rtcreportingd',
    'com.apple.symptomsd',
    'com.apple.triald',
    'com.apple.nand.aspcarry',
    'com.apple.healthd',
    'com.apple.fitcore',
    'com.apple.fitcore.session',
    'com.apple.fitnesscoachingd',
    'com.apple.homed',
    'com.apple.icloud.fmfd',
    'com.apple.icloud.fmflocatord',
    'com.apple.icloud.findmydeviced',
    'com.apple.icloud.searchpartyd',
    'com.apple.routined',
    'com.apple.ap.adprivacyd',
    'com.apple.ap.promotedcontentd',
    'com.apple.mobile.softwareupdated',
    'com.apple.softwareupdateservicesd',
    'com.apple.MTLAssetUpgraderD',
    'com.apple.betaenrollmentd',
    'com.apple.remotemanagementd',
    'com.apple.ckdiscretionaryd',
    'com.apple.cloudd',
    'com.apple.security.cloudkeychainproxy3',
    'com.apple.protectedcloudstorage.protectedcloudkeysyncing',
    'com.apple.syncdefaultsd',
    'com.apple.itunescloudd',
    'com.apple.storebookkeeperd',
    'com.apple.watchlistd',
    'com.apple.sociallayerd',
    'com.apple.familynotificationd',
    'com.apple.ScreenTimeAgent',
    'com.apple.ManagedSettingsAgent',
    'com.apple.peopled',
    'com.apple.parsecd',
    'com.apple.searchd',
    'com.apple.spotlight.IndexAgent',
    'com.apple.spotlightknowledged',
    'com.apple.corespotlightservice',
    'com.apple.photoanalysisd',
    'com.apple.mediaanalysisd',
    'com.apple.cloudphotod',
)

DEMOTED_SCHEDULERS = (
    'com.apple.dasd',
    'com.apple.chronod',
)

ACCESSIBILITY_PREFS = {
    'ReduceMotionEnabled': True,
    'EnhancedBackgroundContrastEnabled': True,
}

ZH_CN_GLOBAL_PREFS = {
    'AppleLanguages': ['zh-Hans-CN', 'en-US'],
    'AppleLocale': 'zh_CN',
    'AppleKeyboards': [
        'zh_Hans-Pinyin@sw=Pinyin-Simplified;hw=Automatic',
        'en_US@sw=QWERTY;hw=Automatic',
        'emoji@sw=Emoji',
    ],
    'AppleKeyboardsExpanded': 1,
}

JETSAM_DAEMON_BUMPS = {
    'com.apple.SpringBoard': {'ActiveSoftMemoryLimit': 512, 'InactiveSoftMemoryLimit': 384},
    'com.apple.backboardd': {'ActiveSoftMemoryLimit': 256, 'InactiveSoftMemoryLimit': 192},
    'com.apple.lsd': {'ActiveSoftMemoryLimit': 64, 'InactiveHardMemoryLimit': 48},
    'com.apple.containermanagerd': {'ActiveSoftMemoryLimit': 32},
}

_STRIP_TRIGGER_KEYS = (
    'KeepAlive', 'LaunchEvents', 'PublishesEvents',
    'StartInterval', 'StartCalendarInterval', 'WatchPaths',
)


def _throttle_job(job, throttle_interval=300, demote_process_type=False):
    job['RunAtLoad'] = False
    for key in _STRIP_TRIGGER_KEYS:
        job.pop(key, None)
    job['ThrottleInterval'] = throttle_interval
    if demote_process_type:
        job['ProcessType'] = 'Background'


def _discover_tts_extensions(root):
    """Locate live-observed TTS AudioUnit .appex bundles without touching non-TTS audio plugins."""
    found = []
    seen = set()

    def _add(parent_dir, bundle_name):
        if bundle_name not in TTS_AUDIOUNIT_BUNDLES:
            return
        src = f'{parent_dir}/{bundle_name}'
        if src not in seen and root.exists(src):
            seen.add(src)
            found.append((parent_dir, bundle_name))

    for parent_dir, bundle_name in TTS_AUDIOUNIT_EXTENSIONS:
        _add(parent_dir, bundle_name)

    # Also scan live GuestRoot / MountedRoot framework PlugIns trees strictly for
    # the 3 target TTS bundle names in case a 20H392 build places one under a sibling framework.
    scan_globs = (
        '/System/Library/PrivateFrameworks/*/PlugIns/*.appex',
        '/System/Library/Frameworks/*/PlugIns/*.appex',
        '/System/Library/ExtensionKit/Extensions/*.appex',
    )
    guest = getattr(root, 'guest', None)
    if guest is not None and hasattr(guest, 'glob_expand'):
        for pattern in scan_globs:
            for match in sorted(guest.glob_expand(pattern)):
                parent_dir, _, bundle_name = match.rpartition('/')
                _add(parent_dir, bundle_name)
    else:
        mount_root = getattr(root, 'root', None)
        if isinstance(mount_root, Path):
            for pattern in scan_globs:
                for p in sorted(mount_root.glob(pattern.lstrip('/'))):
                    rel = '/' + p.relative_to(mount_root).as_posix()
                    parent_dir, _, bundle_name = rel.rpartition('/')
                    _add(parent_dir, bundle_name)

    return found


def _disable_tts_extensions(root):
    disabled = []
    for parent_dir, bundle_name in _discover_tts_extensions(root):
        src = f'{parent_dir}/{bundle_name}'
        disabled_dir = f'{parent_dir}.disabled'
        dst = f'{disabled_dir}/{bundle_name}'
        if root.exists(dst):
            raise ValueError(f'Disabled TTS AudioUnit extension already exists: {dst}')
        root.directory(disabled_dir, 0)
        root.move(src, dst)
        disabled.append({'from': src, 'to': dst})
    return disabled


def prepare_zh_cn_locale(root, enabled=False):
    """Opt-in Simplified Chinese (zh-Hans-CN / zh_CN) + Pinyin keyboard defaults."""
    if not enabled:
        return {'zh_cn': False}
    version = plistlib.loads(root.read(VERSION))
    if version.get('ProductBuildVersion') != '20H392':
        raise ValueError('Chinese localization requires verified 20H392 rootfs')

    for d in ('/private/var/mobile/Library', '/private/var/mobile/Library/Preferences'):
        root.directory(d, 501)

    existing = {}
    before_sha = None
    if root.exists(GLOBAL_PREFERENCES):
        raw = root.read(GLOBAL_PREFERENCES)
        before_sha = hashlib.sha256(raw).hexdigest()
        loaded = plistlib.loads(raw)
        if not isinstance(loaded, dict):
            raise ValueError('Unexpected .GlobalPreferences.plist structure')
        existing = loaded

    for k, v in ZH_CN_GLOBAL_PREFS.items():
        existing[k] = list(v) if isinstance(v, list) else v

    encoded = plistlib.dumps(existing, fmt=plistlib.FMT_BINARY)
    root.write(GLOBAL_PREFERENCES, encoded, uid=501, mode=0o600)
    if root.read(GLOBAL_PREFERENCES) != encoded:
        raise ValueError('.GlobalPreferences.plist write verification failed')

    after_sha = hashlib.sha256(encoded).hexdigest()
    return {
        'zh_cn': True,
        'zh_cn_details': {
            'path': GLOBAL_PREFERENCES,
            'preferences': {
                k: (list(v) if isinstance(v, list) else v)
                for k, v in ZH_CN_GLOBAL_PREFS.items()
            },
            'before_sha256': before_sha,
            'after_sha256': after_sha,
        },
    }


def prepare_perf_compat(root, enabled=False, *, zh_cn=False):
    if not enabled and not zh_cn:
        return {'perf_compat': False}

    result = {'perf_compat': False}
    if enabled:
        version = plistlib.loads(root.read(VERSION))
        if version.get('ProductBuildVersion') != '20H392':
            raise ValueError('Performance compatibility requires verified 20H392 rootfs')

        all_targets = (
            set(CRASHLOOP_AND_ABSENT_HW)
            | set(TTS_CRASHLOOP_DAEMONS)
            | set(HEAVY_BACKGROUND_DAEMONS)
            | set(DEMOTED_SCHEDULERS)
        )
        overlap = all_targets & PROTECTED_DAEMONS
        if overlap:
            raise ValueError(f'Refusing to throttle protected daemons: {sorted(overlap)}')

        launchd_raw = root.read(LAUNCHD)
        launchd = plistlib.loads(launchd_raw)
        jobs = launchd.get('LaunchDaemons')
        if not isinstance(jobs, dict):
            raise ValueError('Unexpected launchd.plist structure')

        throttled_crashloops = []
        throttled_tts_daemons = []
        throttled_background = []
        demoted_schedulers = []

        for name in CRASHLOOP_AND_ABSENT_HW:
            key = '/System/Library/LaunchDaemons/' + name + '.plist'
            if key in jobs and isinstance(jobs[key], dict):
                _throttle_job(jobs[key], throttle_interval=300)
                throttled_crashloops.append(name)

        for name in TTS_CRASHLOOP_DAEMONS:
            key = '/System/Library/LaunchDaemons/' + name + '.plist'
            if key in jobs and isinstance(jobs[key], dict):
                _throttle_job(jobs[key], throttle_interval=300)
                throttled_tts_daemons.append(name)

        for name in HEAVY_BACKGROUND_DAEMONS:
            key = '/System/Library/LaunchDaemons/' + name + '.plist'
            if key in jobs and isinstance(jobs[key], dict):
                _throttle_job(jobs[key], throttle_interval=300)
                throttled_background.append(name)

        for name in DEMOTED_SCHEDULERS:
            key = '/System/Library/LaunchDaemons/' + name + '.plist'
            if key in jobs and isinstance(jobs[key], dict):
                _throttle_job(jobs[key], throttle_interval=60, demote_process_type=True)
                demoted_schedulers.append(name)

        launchd_new = plistlib.dumps(launchd, fmt=plistlib.FMT_BINARY, sort_keys=False)
        root.write(LAUNCHD, launchd_new)
        if root.read(LAUNCHD) != launchd_new:
            raise ValueError('launchd.plist perf-compat write verification failed')

        changes = [{
            'path': LAUNCHD,
            'before_sha256': hashlib.sha256(launchd_raw).hexdigest(),
            'after_sha256': hashlib.sha256(launchd_new).hexdigest(),
        }]

        disabled_tts_extensions = _disable_tts_extensions(root)

        for d in ('/private/var/mobile/Library', '/private/var/mobile/Library/Preferences'):
            root.directory(d, 501)
        acc_existing = {}
        acc_before = None
        if root.exists(ACCESSIBILITY):
            raw = root.read(ACCESSIBILITY)
            acc_before = hashlib.sha256(raw).hexdigest()
            loaded = plistlib.loads(raw)
            if not isinstance(loaded, dict):
                raise ValueError('Unexpected Accessibility plist structure')
            acc_existing = loaded
        acc_existing.update(ACCESSIBILITY_PREFS)
        acc_data = plistlib.dumps(acc_existing, fmt=plistlib.FMT_BINARY)
        root.write(ACCESSIBILITY, acc_data, uid=501, mode=0o600)
        if root.read(ACCESSIBILITY) != acc_data:
            raise ValueError('Accessibility plist write verification failed')
        changes.append({
            'path': ACCESSIBILITY,
            'before_sha256': acc_before,
            'after_sha256': hashlib.sha256(acc_data).hexdigest(),
        })

        jetsam_tuned = []
        for jp_path in JETSAM_PLISTS:
            if not root.exists(jp_path):
                continue
            raw = root.read(jp_path)
            jp = plistlib.loads(raw)
            daemon_ov = jp.get('Version4', {}).get('Daemon', {}).get('Override')
            if not isinstance(daemon_ov, dict):
                continue
            modified = False
            for dname, bumps in JETSAM_DAEMON_BUMPS.items():
                entry = daemon_ov.get(dname)
                if isinstance(entry, dict):
                    for k, v in bumps.items():
                        if entry.get(k, 0) < v:
                            entry[k] = v
                            modified = True
            if modified:
                new_raw = plistlib.dumps(jp, fmt=plistlib.FMT_BINARY, sort_keys=False)
                root.write(jp_path, new_raw)
                if root.read(jp_path) != new_raw:
                    raise ValueError(f'Jetsam plist write verification failed: {jp_path}')
                jetsam_tuned.append(jp_path)
                changes.append({
                    'path': jp_path,
                    'before_sha256': hashlib.sha256(raw).hexdigest(),
                    'after_sha256': hashlib.sha256(new_raw).hexdigest(),
                })

        result = {
            'perf_compat': True,
            'perf_compat_details': {
                'throttled_crashloops': throttled_crashloops,
                'throttled_tts_daemons': throttled_tts_daemons,
                'disabled_tts_extensions': disabled_tts_extensions,
                'throttled_background_count': len(throttled_background),
                'throttled_background': throttled_background,
                'demoted_schedulers': demoted_schedulers,
                'accessibility_prefs': dict(ACCESSIBILITY_PREFS),
                'jetsam_tuned': jetsam_tuned,
                'changes': changes,
            },
        }

    if zh_cn:
        loc = prepare_zh_cn_locale(root, enabled=True)
        result.update(loc)
        if enabled:
            result['perf_compat_details']['changes'].append({
                'path': loc['zh_cn_details']['path'],
                'before_sha256': loc['zh_cn_details']['before_sha256'],
                'after_sha256': loc['zh_cn_details']['after_sha256'],
            })

    return result
