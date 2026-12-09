'''Opt-in performance and smoothness profile for OnePlus Ace 5 iOS 16 rootfs.

Silences confirmed absent-hardware crash-loops (bluetoothd, fairplayd.H2,
driverkitd), throttles heavy offline AI/telemetry/Watch/NFC/cloud background
daemons in /System/Library/xpc/launchd.plist, enables Reduce Motion + Reduce
Transparency to ease CPU software compositing, and adjusts D22 Jetsam limits
for 4-6 GiB RAM configurations.

Never disables core UI/system daemons and never touches activation or DRM code.
'''
import hashlib
import plistlib
from ios16_root_layout import VERSION

LAUNCHD = '/System/Library/xpc/launchd.plist'
ACCESSIBILITY = '/private/var/mobile/Library/Preferences/com.apple.Accessibility.plist'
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

JETSAM_DAEMON_BUMPS = {
    'com.apple.SpringBoard': {'ActiveSoftMemoryLimit': 512, 'InactiveSoftMemoryLimit': 384},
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


def prepare_perf_compat(root, enabled=False):
    if not enabled:
        return {'perf_compat': False}
    version = plistlib.loads(root.read(VERSION))
    if version.get('ProductBuildVersion') != '20H392':
        raise ValueError('Performance compatibility requires verified 20H392 rootfs')

    all_targets = set(CRASHLOOP_AND_ABSENT_HW) | set(HEAVY_BACKGROUND_DAEMONS) | set(DEMOTED_SCHEDULERS)
    overlap = all_targets & PROTECTED_DAEMONS
    if overlap:
        raise ValueError(f'Refusing to throttle protected daemons: {sorted(overlap)}')

    launchd_raw = root.read(LAUNCHD)
    launchd = plistlib.loads(launchd_raw)
    jobs = launchd.get('LaunchDaemons')
    if not isinstance(jobs, dict):
        raise ValueError('Unexpected launchd.plist structure')

    throttled_crashloops = []
    throttled_background = []
    demoted_schedulers = []

    for name in CRASHLOOP_AND_ABSENT_HW:
        key = '/System/Library/LaunchDaemons/' + name + '.plist'
        if key in jobs and isinstance(jobs[key], dict):
            _throttle_job(jobs[key], throttle_interval=300)
            throttled_crashloops.append(name)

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

    return {
        'perf_compat': True,
        'perf_compat_details': {
            'throttled_crashloops': throttled_crashloops,
            'throttled_background_count': len(throttled_background),
            'throttled_background': throttled_background,
            'demoted_schedulers': demoted_schedulers,
            'accessibility_prefs': dict(ACCESSIBILITY_PREFS),
            'jetsam_tuned': jetsam_tuned,
            'changes': changes,
        },
    }
