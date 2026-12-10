"""Opt-in Files.app/Share Sheet HFSX compatibility, open-source /var/jb rootless
environment, and CJK rootfs asset verification for OnePlus Ace 5 iOS 16 (20H392).

Strictly scoped to legitimate developer/system functionality:
- HFSX compatibility directories, preferences, FeatureFlags overrides, Jetsam
  headroom, and daemon verification for Files.app / LocalStorageFileProvider /
  Share Sheet.
- Clean /private/var/jb rootless FHS hierarchy, /var/jb symlink verification,
  safe opt-in org.giulia.jb-boot launchd helper, optional import of user-supplied
  open-source ARM64 iOS binaries (e.g. Procursus / bash / zsh / coreutils /
  OpenSSH / Dropbear), and deterministic Mach-O CDHash manifest export for
  GiuliaAMFI v2 trust-cache registration.
- Read-only verification of 20H392 CJK fonts and Pinyin linguistic assets.

Never touches activation records, accounts, FairPlay, or system DRM components.
"""
import hashlib
import json
from pathlib import Path, PurePosixPath
import plistlib
import struct
import tarfile

from ios16_perf_compat import (
    CRASHLOOP_AND_ABSENT_HW,
    DEMOTED_SCHEDULERS,
    HEAVY_BACKGROUND_DAEMONS,
    JETSAM_PLISTS,
    TTS_CRASHLOOP_DAEMONS,
)
from ios16_root_layout import VERSION
from ios16_startup_compat import JOBS as STARTUP_CELLULAR_JOBS, LAUNCHD
from ios16_trust_catalog import _arm64_slice, code_hash_entries, entitlements_summary

EXPECTED_BUILD = '20H392'

# ---------------------------------------------------------------------------
# Files.app & System Share Sheet HFSX compatibility constants
# ---------------------------------------------------------------------------

FILES_REQUIRED_DAEMONS = (
    'com.apple.FileProvider',
    'com.apple.FileCoordination',
    'com.apple.fseventsd',
    'com.apple.sharingd',
    'com.apple.pasteboard.pasted',
    'com.apple.quicklook.ThumbnailsAgent',
    'com.apple.pluginkit.pkd',
)

HFSX_THROTTLED_DAEMONS = (
    'com.apple.filesystems.apfs_iosd',
)

FILES_MOBILE_DIRECTORIES = (
    '/private/var/mobile/Documents',
    '/private/var/mobile/Library',
    '/private/var/mobile/Library/Mobile Documents',
    '/private/var/mobile/Library/Application Support',
    '/private/var/mobile/Library/Application Support/FileProvider',
    '/private/var/mobile/Library/CloudStorage',
    '/private/var/mobile/Library/LiveFiles',
    '/private/var/mobile/Library/Preferences',
    '/private/var/mobile/Containers',
    '/private/var/mobile/Containers/Data',
    '/private/var/mobile/Containers/Data/Application',
    '/private/var/mobile/Containers/Shared',
    '/private/var/mobile/Containers/Shared/AppGroup',
)

DOCUMENTS_APP_PREFS = '/private/var/mobile/Library/Preferences/com.apple.DocumentsApp.plist'
FILEPROVIDER_PREFS = '/private/var/mobile/Library/Preferences/com.apple.FileProvider.plist'
LOCALSTORAGE_PREFS = '/private/var/mobile/Library/Preferences/com.apple.FileProvider.LocalStorage.plist'

# Preference keys verified in 20H392 Files.app, fileproviderd, and LocalStorageFileProvider.
FILES_PREFERENCES = {
    DOCUMENTS_APP_PREFS: {
        'ShowFilenameExtensionsKey': True,
        'UseDSEnumForLocalStorage': False,
    },
    FILEPROVIDER_PREFS: {
        'FPICloudDriveOnFPFSEnabled': False,
    },
    LOCALSTORAGE_PREFS: {
        'showsAppContainers': True,
    },
}

# Non-destructive FeatureFlags overrides read via /Library/Preferences -> ../private/var/preferences.
# Keys verified against /System/Library/FeatureFlags/Domain/*.plist in 20H392.
FEATUREFLAGS_DIRS = (
    '/private/var/preferences',
    '/private/var/preferences/FeatureFlags',
    '/private/var/preferences/FeatureFlags/Domain',
)

FILES_FEATUREFLAG_OVERRIDES = {
    '/private/var/preferences/FeatureFlags/Domain/GenerationalStorage.plist': {
        'ApfsDocID': {'Enabled': False},
    },
    '/private/var/preferences/FeatureFlags/Domain/FileProvider.plist': {
        'DirectoryEviction': {'Enabled': False},
        'EvictUsingPurgeSingleFile': {'Enabled': False},
        'PackageEviction': {'Enabled': False},
        'PeriodicFPCK': {'Enabled': False},
    },
    '/private/var/preferences/FeatureFlags/Domain/iCloudDrive.plist': {
        'requestCKCacheAssetClone': {'Enabled': False},
    },
}

FILES_JETSAM_BUMPS = {
    'com.apple.FileProvider': {'ActiveSoftMemoryLimit': 48, 'InactiveHardMemoryLimit': 32},
    'com.apple.fseventsd': {'ActiveSoftMemoryLimit': 24, 'InactiveHardMemoryLimit': 16},
    'com.apple.sharingd': {'ActiveSoftMemoryLimit': 64, 'InactiveHardMemoryLimit': 48},
    'com.apple.pluginkit.pkd': {'ActiveSoftMemoryLimit': 32, 'InactiveHardMemoryLimit': 24},
}

STAGED_FILES_INFO = '/private/var/staged_system_apps/Files.app/Info.plist'
LOCALSTORAGE_APPEX_INFO = (
    '/System/Library/Frameworks/FileProvider.framework/PlugIns/'
    'LocalStorageFileProvider.appex/Info.plist'
)

# ---------------------------------------------------------------------------
# Rootless /var/jb FHS scaffold, jb-boot fast-path, and Mach-O trust manifest
# ---------------------------------------------------------------------------

JB_ROOT = '/private/var/jb'
JB_PUBLIC_ROOT = '/var/jb'
JB_BOOT_PLIST = '/Library/LaunchDaemons/org.giulia.jb-boot.plist'
JB_BOOT_SCRIPT = '/private/var/jb/etc/jb-boot.sh'
JB_PROFILE = '/private/var/jb/etc/profile'
JB_PROFILE_D = '/private/var/jb/etc/profile.d/giulia-jb.sh'
JB_MANIFEST_PATH = '/private/var/jb/etc/giulia-jb-manifest.json'
JB_SSH_CONF = '/private/var/jb/etc/jb-ssh.conf'
JB_SSH_PLIST = '/private/var/jb/Library/LaunchDaemons/org.giulia.jb-ssh.plist'

JB_DEFAULT_PATH = (
    '/var/jb/usr/local/bin:/var/jb/usr/bin:/var/jb/bin:'
    '/var/jb/usr/sbin:/var/jb/sbin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin'
)

JB_DIRECTORIES = (
    ('/private/var/jb', 0, 0o755),
    ('/private/var/jb/Applications', 0, 0o755),
    ('/private/var/jb/Library', 0, 0o755),
    ('/private/var/jb/Library/LaunchDaemons', 0, 0o755),
    ('/private/var/jb/bin', 0, 0o755),
    ('/private/var/jb/etc', 0, 0o755),
    ('/private/var/jb/etc/dropbear', 0, 0o755),
    ('/private/var/jb/etc/profile.d', 0, 0o755),
    ('/private/var/jb/etc/ssh', 0, 0o755),
    ('/private/var/jb/sbin', 0, 0o755),
    ('/private/var/jb/usr', 0, 0o755),
    ('/private/var/jb/usr/bin', 0, 0o755),
    ('/private/var/jb/usr/lib', 0, 0o755),
    ('/private/var/jb/usr/libexec', 0, 0o755),
    ('/private/var/jb/usr/local', 0, 0o755),
    ('/private/var/jb/usr/local/bin', 0, 0o755),
    ('/private/var/jb/usr/sbin', 0, 0o755),
    ('/private/var/jb/usr/share', 0, 0o755),
    ('/private/var/jb/var', 0, 0o755),
    ('/private/var/jb/var/cache', 0, 0o755),
    ('/private/var/jb/var/lib', 0, 0o755),
    ('/private/var/jb/var/lib/dpkg', 0, 0o755),
    ('/private/var/jb/var/log', 0, 0o755),
    ('/private/var/jb/var/run', 0, 0o755),
    ('/private/var/jb/var/tmp', 0, 0o1777),
)

JB_SHELL_CANDIDATES = (
    '/private/var/jb/usr/bin/sh',
    '/private/var/jb/bin/sh',
    '/private/var/jb/usr/bin/bash',
    '/private/var/jb/bin/bash',
    '/private/var/jb/usr/bin/zsh',
)

JB_SSH_CANDIDATES = (
    ('dropbear', '/private/var/jb/usr/sbin/dropbear'),
    ('dropbear', '/private/var/jb/sbin/dropbear'),
    ('openssh', '/private/var/jb/usr/sbin/sshd'),
    ('openssh', '/private/var/jb/sbin/sshd'),
)

_MACHO_MAGICS = frozenset({
    b'\xcf\xfa\xed\xfe',  # MH_MAGIC_64 (LE)
    b'\xfe\xed\xfa\xcf',  # MH_CIGAM_64 (BE)
    b'\xce\xfa\xed\xfe',  # MH_MAGIC (32-bit LE)
    b'\xfe\xed\xfa\xce',  # MH_CIGAM (32-bit BE)
    b'\xca\xfe\xba\xbe',  # FAT_MAGIC (BE)
    b'\xbe\xba\xfe\xca',  # FAT_CIGAM (LE)
})

_MAX_SINGLE_FILE_BYTES = 64 * 1024 * 1024
_MAX_TOTAL_BOOTSTRAP_BYTES = 512 * 1024 * 1024
_STRIP_TRIGGER_KEYS = (
    'KeepAlive', 'LaunchEvents', 'PublishesEvents',
    'StartInterval', 'StartCalendarInterval', 'WatchPaths',
)

# ---------------------------------------------------------------------------
# CJK fonts & Pinyin linguistic assets verified in 20H392
# ---------------------------------------------------------------------------

CJK_REQUIRED_ASSETS = (
    '/System/Library/Fonts/LanguageSupport/PingFang.ttc',
    '/System/Library/Fonts/Core/HiraginoKakuGothic.ttc',
    '/System/Library/Fonts/CoreUI/HiraginoMaruGothProN.ttc',
    '/System/Library/Fonts/AppFonts/HiraginoMincho.ttc',
    '/System/Library/Fonts/Core/AppleSDGothicNeo.ttc',
    '/System/Library/Fonts/CoreAddition/AppleColorEmoji-160px.ttc',
    '/System/Library/TextInput/TextInput_zh.bundle/InputMode_zh.plist',
    '/System/Library/TextInput/TextInput_zh.bundle/Keyboard-zh_Hans-Pinyin.plist',
    '/System/Library/LinguisticData/RequiredAssets_zh-Hans.bundle/AssetData/sys.dic',
    '/System/Library/LinguisticData/RequiredAssets_zh-Hans.bundle/AssetData/lexicon.dat',
    '/System/Library/CoreServices/SpringBoard.app/zh_CN.lproj',
    '/Applications/Preferences.app/zh_CN.lproj',
    '/private/var/staged_system_apps/Files.app/zh_CN.lproj',
)

# ---------------------------------------------------------------------------
# Shared root helpers
# ---------------------------------------------------------------------------


def _mkdir(root, path, uid, mode=0o755):
    try:
        root.directory(path, uid, mode=mode)
    except TypeError:
        root.directory(path, uid)


def _mkdir_parents(root, path, uid, mode=0o755):
    parts = PurePosixPath(path).parts
    if not parts or parts[0] != '/':
        raise ValueError(f'Expected absolute guest path: {path}')
    current = ''
    last = len(parts) - 1
    for idx, part in enumerate(parts[1:], start=1):
        current = f'{current}/{part}'
        _mkdir(root, current, uid, mode=(mode if idx == last else 0o755))


def _verify_build(root, context):
    version = plistlib.loads(root.read(VERSION))
    if version.get('ProductBuildVersion') != EXPECTED_BUILD:
        raise ValueError(f'{context} requires verified {EXPECTED_BUILD} rootfs')


def _merge_plist(root, path, updates, *, uid, mode, fmt):
    before_sha = None
    existing = {}
    if root.exists(path):
        raw = root.read(path)
        before_sha = hashlib.sha256(raw).hexdigest()
        loaded = plistlib.loads(raw)
        if not isinstance(loaded, dict):
            raise ValueError(f'Expected plist dictionary at {path}')
        existing = loaded
    merged = dict(existing)
    for k, v in updates.items():
        if isinstance(v, dict) and isinstance(merged.get(k), dict):
            nested = dict(merged[k])
            nested.update(v)
            merged[k] = nested
        else:
            merged[k] = v
    encoded = plistlib.dumps(merged, fmt=fmt, sort_keys=True)
    return {
        'path': path,
        'uid': uid,
        'mode': mode,
        'before_sha256': before_sha,
        'after_sha256': hashlib.sha256(encoded).hexdigest(),
        'encoded': encoded,
    }


def _check_no_files_daemon_pruning():
    throttled = (
        set(CRASHLOOP_AND_ABSENT_HW)
        | set(TTS_CRASHLOOP_DAEMONS)
        | set(HEAVY_BACKGROUND_DAEMONS)
        | set(DEMOTED_SCHEDULERS)
    )
    overlap = set(FILES_REQUIRED_DAEMONS) & throttled
    if overlap:
        raise ValueError(f'Required Files/ShareSheet daemons overlap perf_compat targets: {sorted(overlap)}')
    startup_names = {Path(j).stem for j in STARTUP_CELLULAR_JOBS}
    startup_overlap = set(FILES_REQUIRED_DAEMONS) & startup_names
    if startup_overlap:
        raise ValueError(f'Required Files/ShareSheet daemons overlap startup_compat targets: {sorted(startup_overlap)}')


# ---------------------------------------------------------------------------
# Public API 1: Files.app & Share Sheet HFSX compatibility
# ---------------------------------------------------------------------------


def prepare_files_compat(root, enabled=False):
    """Apply opt-in Files.app & System Share Sheet HFSX compatibility fixes."""
    if not enabled:
        return {'files_compat': False}

    _verify_build(root, 'Files.app HFSX compatibility')
    _check_no_files_daemon_pruning()

    # Preflight launchd.plist before any mutation.
    launchd_raw = root.read(LAUNCHD)
    launchd = plistlib.loads(launchd_raw)
    jobs = launchd.get('LaunchDaemons')
    if not isinstance(jobs, dict):
        raise ValueError('Unexpected launchd.plist structure')

    verified_daemons = []
    for daemon in FILES_REQUIRED_DAEMONS:
        job_key = f'/System/Library/LaunchDaemons/{daemon}.plist'
        job = jobs.get(job_key)
        if not isinstance(job, dict):
            raise ValueError(f'Required Files/ShareSheet daemon missing from launchd.plist: {daemon}')
        if job.get('Disabled') is True:
            raise ValueError(f'Required Files/ShareSheet daemon is disabled: {daemon}')
        verified_daemons.append(daemon)

    throttled_apfs = []
    for daemon in HFSX_THROTTLED_DAEMONS:
        job_key = f'/System/Library/LaunchDaemons/{daemon}.plist'
        job = jobs.get(job_key)
        if isinstance(job, dict):
            job['RunAtLoad'] = False
            for key in _STRIP_TRIGGER_KEYS:
                job.pop(key, None)
            job['ThrottleInterval'] = 300
            job['ProcessType'] = 'Background'
            throttled_apfs.append(daemon)

    launchd_new = plistlib.dumps(launchd, fmt=plistlib.FMT_BINARY, sort_keys=False)

    # Preflight all preference plists and FeatureFlags overrides.
    pending_writes = []
    for path, updates in FILES_PREFERENCES.items():
        pending_writes.append(_merge_plist(root, path, updates, uid=501, mode=0o600, fmt=plistlib.FMT_BINARY))
    for path, updates in FILES_FEATUREFLAG_OVERRIDES.items():
        pending_writes.append(_merge_plist(root, path, updates, uid=0, mode=0o644, fmt=plistlib.FMT_XML))

    # Preflight Jetsam plists.
    pending_jetsam = []
    for jp_path in JETSAM_PLISTS:
        if not root.exists(jp_path):
            continue
        raw = root.read(jp_path)
        jp = plistlib.loads(raw)
        daemon_ov = jp.get('Version4', {}).get('Daemon', {}).get('Override')
        if not isinstance(daemon_ov, dict):
            continue
        modified = False
        for dname, bumps in FILES_JETSAM_BUMPS.items():
            entry = daemon_ov.get(dname)
            if isinstance(entry, dict):
                for k, v in bumps.items():
                    if entry.get(k, 0) < v:
                        entry[k] = v
                        modified = True
        if modified:
            new_raw = plistlib.dumps(jp, fmt=plistlib.FMT_BINARY, sort_keys=False)
            pending_jetsam.append({
                'path': jp_path,
                'before_sha256': hashlib.sha256(raw).hexdigest(),
                'after_sha256': hashlib.sha256(new_raw).hexdigest(),
                'encoded': new_raw,
            })

    # Commit phase (all preflight checks succeeded).
    for d in FILES_MOBILE_DIRECTORIES:
        _mkdir(root, d, 501, mode=0o755)
    for d in FEATUREFLAGS_DIRS:
        _mkdir(root, d, 0, mode=0o755)

    changes = []
    if throttled_apfs:
        root.write(LAUNCHD, launchd_new)
        if root.read(LAUNCHD) != launchd_new:
            raise ValueError('launchd.plist files-compat write verification failed')
        changes.append({
            'path': LAUNCHD,
            'before_sha256': hashlib.sha256(launchd_raw).hexdigest(),
            'after_sha256': hashlib.sha256(launchd_new).hexdigest(),
        })

    for item in pending_writes:
        root.write(item['path'], item['encoded'], uid=item['uid'], mode=item['mode'])
        if root.read(item['path']) != item['encoded']:
            raise ValueError(f'Files-compat write verification failed: {item["path"]}')
        changes.append({
            'path': item['path'],
            'before_sha256': item['before_sha256'],
            'after_sha256': item['after_sha256'],
        })

    jetsam_tuned = []
    for item in pending_jetsam:
        root.write(item['path'], item['encoded'])
        if root.read(item['path']) != item['encoded']:
            raise ValueError(f'Files-compat Jetsam write verification failed: {item["path"]}')
        jetsam_tuned.append(item['path'])
        changes.append({
            'path': item['path'],
            'before_sha256': item['before_sha256'],
            'after_sha256': item['after_sha256'],
        })

    return {
        'files_compat': True,
        'files_compat_details': {
            'directories': list(FILES_MOBILE_DIRECTORIES),
            'verified_daemons': verified_daemons,
            'throttled_apfs_daemons': throttled_apfs,
            'preferences': {k: dict(v) for k, v in FILES_PREFERENCES.items()},
            'featureflag_overrides': sorted(FILES_FEATUREFLAG_OVERRIDES),
            'jetsam_tuned': jetsam_tuned,
            'staged_files_app_present': root.exists(STAGED_FILES_INFO),
            'local_storage_appex_present': root.exists(LOCALSTORAGE_APPEX_INFO),
            'changes': changes,
            'hardware_verified': False,
        },
    }


# ---------------------------------------------------------------------------
# Public API 2: Open-source /var/jb rootless bootstrap inspection & staging
# ---------------------------------------------------------------------------


def is_macho_bytes(data):
    return len(data) >= 4 and data[:4] in _MACHO_MAGICS


def inspect_arm64_macho(data):
    """Validate an iOS ARM64 Mach-O executable/dylib/bundle and collect CDHashes."""
    thin = _arm64_slice(data)
    if len(thin) < 32:
        raise ValueError('Truncated ARM64 Mach-O header')
    cpu, subtype, filetype = struct.unpack_from('<III', thin, 4)
    if cpu != 0x100000c or (subtype & 0xffffff) != 0:
        raise ValueError('Only standard ARM64 Mach-O binaries are supported (not arm64e)')
    if filetype not in (2, 6, 8):
        raise ValueError(f'Unsupported Mach-O filetype {filetype} (expected execute/dylib/bundle)')
    count, commands_size = struct.unpack_from('<II', thin, 16)
    at = 32
    platform = None
    if count > 4096 or at + commands_size > len(thin):
        raise ValueError('Invalid Mach-O load commands')
    for _ in range(count):
        if at + 8 > 32 + commands_size:
            raise ValueError('Truncated Mach-O load command')
        command, length = struct.unpack_from('<II', thin, at)
        if length < 8 or at + length > 32 + commands_size:
            raise ValueError('Invalid Mach-O load command length')
        if command == 0x32:  # LC_BUILD_VERSION
            if length < 24 or platform is not None:
                raise ValueError('Invalid LC_BUILD_VERSION command')
            platform = struct.unpack_from('<I', thin, at + 8)[0]
        elif command == 0x25:  # LC_VERSION_MIN_IPHONEOS
            if length < 16 or platform is not None:
                raise ValueError('Invalid LC_VERSION_MIN_IPHONEOS command')
            platform = 2
        at += length
    if at != 32 + commands_size or platform not in (2, 7):
        raise ValueError('Expected iOS/iOS-simulator ARM64 Mach-O (macOS binaries rejected)')
    entries = code_hash_entries(data)
    ent = entitlements_summary(data)
    return {
        'sha256': hashlib.sha256(data).hexdigest(),
        'size': len(data),
        'filetype': filetype,
        'platform': platform,
        'cdhashes': [e['cdhash'].hex() for e in entries],
        'cdhash_entries': [
            {'cdhash': e['cdhash'].hex(), 'hash_type': e['hash_type'], 'algorithm': e['algorithm']}
            for e in entries
        ],
        'has_xml_entitlements': ent['has_xml_entitlements'],
        'has_der_entitlements': ent['has_der_entitlements'],
    }


def _normalize_jb_relpath(raw_name):
    cleaned = raw_name.replace('\\', '/')
    if '\x00' in cleaned:
        raise ValueError(f'NUL byte in bootstrap entry name: {raw_name!r}')
    while cleaned.startswith('./'):
        cleaned = cleaned[2:]
    cleaned = cleaned.lstrip('/')
    for prefix in ('private/var/jb/', 'var/jb/', 'jb/'):
        if cleaned.startswith(prefix):
            cleaned = cleaned[len(prefix):]
            break
    if cleaned in ('', '.', 'private', 'private/var', 'private/var/jb', 'var', 'var/jb', 'jb'):
        return ''
    parts = PurePosixPath(cleaned).parts
    if any(p in ('', '.', '..') for p in parts):
        raise ValueError(f'Unsafe path traversal in bootstrap entry: {raw_name!r}')
    return '/'.join(parts)


def _validate_jb_symlink_target(guest_link_path, target):
    if not target or '\x00' in target:
        raise ValueError(f'Invalid symlink target at {guest_link_path}: {target!r}')
    if target.startswith('/'):
        normalized = PurePosixPath(target)
        if '..' in normalized.parts:
            raise ValueError(f'Symlink target contains parent traversal: {target!r}')
        allowed_prefixes = (
            '/private/var/jb',
            '/var/jb',
            '/usr/lib/',
            '/System/Library/',
        )
        if not any(target == p or target.startswith(p if p.endswith('/') else p + '/')
                   for p in allowed_prefixes):
            raise ValueError(f'Symlink target escapes /var/jb scope: {guest_link_path} -> {target}')
        return
    # Relative symlink: resolve against link's parent inside /private/var/jb.
    parent_parts = list(PurePosixPath(guest_link_path).parent.parts)
    for part in PurePosixPath(target).parts:
        if part in ('', '.'):
            continue
        if part == '..':
            if len(parent_parts) <= 4:  # cannot escape /private/var/jb
                raise ValueError(f'Relative symlink escapes {JB_ROOT}: {guest_link_path} -> {target}')
            parent_parts.pop()
        else:
            parent_parts.append(part)


def _determine_file_mode(relpath, data, source_mode):
    if is_macho_bytes(data) or data.startswith(b'#!'):
        return 0o755
    top_exec_dirs = ('bin/', 'sbin/', 'usr/bin/', 'usr/sbin/', 'usr/local/bin/', 'usr/libexec/')
    if any(relpath.startswith(prefix) for prefix in top_exec_dirs):
        return 0o755
    if source_mode is not None and (source_mode & 0o111):
        return 0o755
    return 0o644


def inspect_jb_bootstrap(source):
    """Validate a local open-source rootless bootstrap directory or tar archive.

    Returns a preflighted staging plan (directories, files, symlinks, Mach-O
    CDHash inventory, and warnings) without modifying any root filesystem.
    """
    src = Path(source).resolve(strict=True)
    directories = set()
    files = {}       # guest_path -> {'data': bytes, 'mode': int}
    symlinks = {}    # guest_path -> target
    macho_inventory = {}
    total_bytes = 0

    def _register_file(relpath, data, source_mode):
        nonlocal total_bytes
        if not relpath:
            return
        if len(data) > _MAX_SINGLE_FILE_BYTES:
            raise ValueError(f'Bootstrap file exceeds 64 MiB safety cap: {relpath}')
        total_bytes += len(data)
        if total_bytes > _MAX_TOTAL_BOOTSTRAP_BYTES:
            raise ValueError('Bootstrap payload exceeds 512 MiB safety cap')
        guest_path = f'{JB_ROOT}/{relpath}'
        if guest_path in files or guest_path in symlinks:
            raise ValueError(f'Duplicate bootstrap entry: {guest_path}')
        if is_macho_bytes(data):
            macho_inventory[guest_path] = inspect_arm64_macho(data)
        mode = _determine_file_mode(relpath, data, source_mode)
        files[guest_path] = {'data': data, 'mode': mode}
        parent = str(PurePosixPath(guest_path).parent)
        if parent.startswith(JB_ROOT):
            directories.add(parent)

    def _register_symlink(relpath, target):
        if not relpath:
            return
        guest_path = f'{JB_ROOT}/{relpath}'
        if guest_path in files or guest_path in symlinks:
            raise ValueError(f'Duplicate bootstrap symlink entry: {guest_path}')
        _validate_jb_symlink_target(guest_path, target)
        symlinks[guest_path] = target
        parent = str(PurePosixPath(guest_path).parent)
        if parent.startswith(JB_ROOT):
            directories.add(parent)

    def _register_dir(relpath):
        if not relpath:
            return
        directories.add(f'{JB_ROOT}/{relpath}')

    if src.is_dir():
        for entry in sorted(src.rglob('*')):
            rel = _normalize_jb_relpath(entry.relative_to(src).as_posix())
            if not rel:
                continue
            if entry.is_symlink():
                _register_symlink(rel, str(entry.readlink()))
            elif entry.is_dir():
                _register_dir(rel)
            elif entry.is_file():
                st = entry.stat()
                _register_file(rel, entry.read_bytes(), st.st_mode)
            else:
                raise ValueError(f'Unsupported bootstrap filesystem object: {entry}')
    elif src.is_file():
        try:
            tf = tarfile.open(src, mode='r:*')
        except tarfile.TarError as exc:
            raise ValueError(f'Expected a directory or tar archive for --jb-rootless: {src}') from exc
        with tf:
            for member in tf.getmembers():
                rel = _normalize_jb_relpath(member.name)
                if not rel:
                    continue
                if member.isdir():
                    _register_dir(rel)
                elif member.issym():
                    _register_symlink(rel, member.linkname)
                elif member.isreg():
                    extracted = tf.extractfile(member)
                    if extracted is None:
                        raise ValueError(f'Unreadable tar member: {member.name}')
                    _register_file(rel, extracted.read(), member.mode)
                else:
                    raise ValueError(f'Unsupported tar member type ({member.type!r}): {member.name}')
    else:
        raise ValueError(f'Bootstrap source not found: {source}')

    unique_hashes = sorted({
        h for rec in macho_inventory.values() for h in rec['cdhashes']
    })
    der_only_warnings = sorted(
        path for path, rec in macho_inventory.items()
        if rec['has_der_entitlements'] and not rec['has_xml_entitlements']
    )
    return {
        'source': str(src),
        'directories': sorted(directories),
        'files': files,
        'symlinks': symlinks,
        'macho_inventory': dict(sorted(macho_inventory.items())),
        'unique_cdhashes': unique_hashes,
        'der_only_entitlement_warnings': der_only_warnings,
        'total_bytes': total_bytes,
    }


def _resolve_jb_executable(candidate, macho_inventory, symlinks, max_depth=8):
    current = candidate
    for _ in range(max_depth):
        rec = macho_inventory.get(current)
        if rec is not None:
            return current if rec['filetype'] == 2 else None
        target = symlinks.get(current)
        if target is None:
            return None
        if target.startswith('/var/jb/'):
            current = JB_ROOT + target[len('/var/jb'):]
        elif target.startswith('/private/var/jb/'):
            current = target
        elif target.startswith('/'):
            return None
        else:
            parts = list(PurePosixPath(current).parent.parts)
            for part in PurePosixPath(target).parts:
                if part in ('', '.'):
                    continue
                if part == '..':
                    if len(parts) <= 4:
                        return None
                    parts.pop()
                else:
                    parts.append(part)
            current = '/' + '/'.join(parts[1:])
    return None


def _build_jb_profile_bytes():
    return (
        '# UniXNU OnePlus Ace 5 (giulia) open-source rootless /var/jb profile\n'
        'export JB_ROOT="/var/jb"\n'
        'export PREFIX="/var/jb"\n'
        f'export PATH="{JB_DEFAULT_PATH}"\n'
        'export TERMINFO="/var/jb/usr/share/terminfo"\n'
        'if [ -z "${LANG:-}" ]; then export LANG="zh_CN.UTF-8"; fi\n'
        'if [ -d /var/jb/etc/profile.d ]; then\n'
        '    for _giulia_prof in /var/jb/etc/profile.d/*.sh; do\n'
        '        [ -r "$_giulia_prof" ] && . "$_giulia_prof"\n'
        '    done\n'
        '    unset _giulia_prof\n'
        'fi\n'
    ).encode('utf-8')


def _build_jb_profile_d_bytes():
    return (
        '# Ensure rootless /var/jb tool paths precede stock minimal iOS /bin\n'
        'export GIULIA_ROOTLESS_JB=1\n'
        'case ":${PATH:-}:" in\n'
        '    *":/var/jb/usr/bin:"*) ;;\n'
        f'    *) export PATH="{JB_DEFAULT_PATH}" ;;\n'
        'esac\n'
    ).encode('utf-8')


def _build_jb_boot_script_bytes():
    return (
        '#!/var/jb/usr/bin/sh\n'
        '# Opt-in rootless fast-path boot helper for OnePlus Ace 5 (giulia).\n'
        '# Safe no-op when no user daemons are enabled.\n'
        'set -eu\n'
        f'export PATH="{JB_DEFAULT_PATH}"\n'
        'export JB_ROOT="/var/jb"\n'
        'LOG="/private/var/jb/var/log/jb-boot.log"\n'
        'mkdir -p /private/var/jb/var/log /private/var/jb/var/run /private/var/jb/var/tmp\n'
        'chmod 1777 /private/var/jb/var/tmp 2>/dev/null || true\n'
        'printf "giulia jb-boot start\\n" >> "$LOG" 2>/dev/null || true\n'
        'if [ -r /var/jb/etc/jb-ssh.conf ]; then\n'
        '    . /var/jb/etc/jb-ssh.conf\n'
        'fi\n'
        'if [ "${GIULIA_JB_SSH_ENABLE:-0}" = "1" ]; then\n'
        '    if [ -x /var/jb/usr/sbin/dropbear ]; then\n'
        '        /var/jb/usr/sbin/dropbear -R -p "${GIULIA_JB_SSH_PORT:-2222}" >> "$LOG" 2>&1 || true\n'
        '    elif [ -x /var/jb/usr/sbin/sshd ] && [ -r /var/jb/etc/ssh/sshd_config ]; then\n'
        '        /var/jb/usr/sbin/sshd -f /var/jb/etc/ssh/sshd_config >> "$LOG" 2>&1 || true\n'
        '    fi\n'
        'fi\n'
        'if [ -x /var/jb/usr/bin/launchctl ] && [ -d /var/jb/Library/LaunchDaemons ]; then\n'
        '    for plist in /var/jb/Library/LaunchDaemons/*.plist; do\n'
        '        [ -r "$plist" ] && /var/jb/usr/bin/launchctl load "$plist" >> "$LOG" 2>&1 || true\n'
        '    done\n'
        'fi\n'
        'printf "giulia jb-boot done\\n" >> "$LOG" 2>/dev/null || true\n'
        'exit 0\n'
    ).encode('utf-8')


def _build_jb_ssh_conf_bytes(ssh_kind):
    return (
        '# Opt-in SSH configuration template for en0 (Wi-Fi) / en1 (USB-NCM).\n'
        '# Disabled by default: provision host keys and ~/.ssh/authorized_keys first,\n'
        '# then set GIULIA_JB_SSH_ENABLE=1.\n'
        f'GIULIA_JB_SSH_IMPL="{ssh_kind}"\n'
        'GIULIA_JB_SSH_ENABLE=0\n'
        'GIULIA_JB_SSH_PORT=2222\n'
        'GIULIA_JB_SSH_INTERFACES="en0 en1"\n'
    ).encode('utf-8')


def _build_jb_ssh_plist(ssh_kind, ssh_guest_path):
    public_bin = JB_PUBLIC_ROOT + ssh_guest_path[len(JB_ROOT):]
    if ssh_kind == 'dropbear':
        prog_args = [public_bin, '-F', '-E', '-s', '-p', '2222']
    else:
        prog_args = [public_bin, '-D', '-e', '-f', '/var/jb/etc/ssh/sshd_config']
    return {
        'Label': 'org.giulia.jb-ssh',
        'UserName': 'root',
        'ProgramArguments': prog_args,
        'EnvironmentVariables': {'PATH': JB_DEFAULT_PATH, 'JB_ROOT': JB_PUBLIC_ROOT},
        'RunAtLoad': False,
        'KeepAlive': False,
        'Disabled': True,
        'ThrottleInterval': 30,
        'StandardOutPath': '/private/var/jb/var/log/jb-ssh.log',
        'StandardErrorPath': '/private/var/jb/var/log/jb-ssh.log',
    }


def _build_jb_boot_plist(program_arguments, *, active):
    return {
        'Label': 'org.giulia.jb-boot',
        'UserName': 'root',
        'ProgramArguments': list(program_arguments),
        'EnvironmentVariables': {
            'PATH': JB_DEFAULT_PATH,
            'JB_ROOT': JB_PUBLIC_ROOT,
        },
        'RunAtLoad': bool(active),
        'KeepAlive': False,
        'Disabled': not bool(active),
        'ThrottleInterval': 30,
        'StandardOutPath': '/private/var/jb/var/log/jb-boot.log',
        'StandardErrorPath': '/private/var/jb/var/log/jb-boot.log',
    }


def _ensure_var_jb_resolution(root):
    has_sym_api = hasattr(root, 'is_symlink') and hasattr(root, 'readlink') and hasattr(root, 'symlink')
    if has_sym_api and root.is_symlink('/var'):
        var_target = root.readlink('/var')
        if var_target in ('private/var', '/private/var'):
            return {
                'mode': 'via_existing_var_symlink',
                'var_target': var_target,
                'path': JB_PUBLIC_ROOT,
                'resolved': JB_ROOT,
            }
        raise ValueError(f'Unexpected /var symlink target: {var_target!r}')
    if has_sym_api:
        if not root.exists('/var'):
            _mkdir(root, '/var', 0, mode=0o755)
        root.symlink(JB_ROOT, JB_PUBLIC_ROOT, uid=0)
        return {
            'mode': 'direct_symlink',
            'path': JB_PUBLIC_ROOT,
            'target': JB_ROOT,
            'resolved': JB_ROOT,
        }
    return {
        'mode': 'logical_alias',
        'path': JB_PUBLIC_ROOT,
        'resolved': JB_ROOT,
    }


def build_jb_manifest(macho_inventory, *, der_only_warnings=()):
    """Build deterministic schema-1 CDHash trust manifest for GiuliaAMFI."""
    unique_hashes = sorted({
        h for rec in macho_inventory.values() for h in rec['cdhashes']
    })
    return {
        'schema': 1,
        'purpose': 'giulia-jb-rootless',
        'build': EXPECTED_BUILD,
        'prefix': JB_ROOT,
        'files': dict(sorted(macho_inventory.items())),
        'unique_cdhashes': len(unique_hashes),
        'der_only_entitlement_warnings': list(der_only_warnings),
        'hardware_verified': False,
    }


def prepare_jb_rootless(root, enabled=False, bootstrap=None):
    """Prepare clean /private/var/jb rootless scaffold and optional open-source bootstrap."""
    if not enabled:
        return {'jb_rootless': False}

    _verify_build(root, 'Rootless /var/jb environment')

    # Preflight bootstrap and launchd.plist before mutating root.
    plan = inspect_jb_bootstrap(bootstrap) if bootstrap else None
    launchd_raw = root.read(LAUNCHD)
    launchd = plistlib.loads(launchd_raw)
    jobs = launchd.get('LaunchDaemons')
    if not isinstance(jobs, dict):
        raise ValueError('Unexpected launchd.plist structure')

    macho_inventory = plan['macho_inventory'] if plan else {}
    staged_symlinks = plan['symlinks'] if plan else {}

    # Detect fast-path jb-boot entrypoint (only active when a real signed ARM64 binary exists).
    boot_entrypoint = None
    boot_program_args = ['/var/jb/usr/libexec/jb-boot']
    if _resolve_jb_executable('/private/var/jb/usr/libexec/jb-boot', macho_inventory, staged_symlinks):
        boot_entrypoint = '/var/jb/usr/libexec/jb-boot'
        boot_program_args = [boot_entrypoint]
    else:
        for shell_path in JB_SHELL_CANDIDATES:
            if _resolve_jb_executable(shell_path, macho_inventory, staged_symlinks):
                public_shell = JB_PUBLIC_ROOT + shell_path[len(JB_ROOT):]
                boot_entrypoint = public_shell
                boot_program_args = [public_shell, '/var/jb/etc/jb-boot.sh']
                break

    jb_boot_active = boot_entrypoint is not None
    jb_boot_job = _build_jb_boot_plist(boot_program_args, active=jb_boot_active)
    jb_boot_xml = plistlib.dumps(jb_boot_job, fmt=plistlib.FMT_XML, sort_keys=True)

    # Detect optional SSH daemon binary (dropbear / OpenSSH sshd).
    detected_ssh = None
    for ssh_kind, ssh_path in JB_SSH_CANDIDATES:
        if _resolve_jb_executable(ssh_path, macho_inventory, staged_symlinks):
            detected_ssh = (ssh_kind, ssh_path)
            break

    # Commit phase: create FHS directories and /var/jb resolution.
    for dpath, uid, mode in JB_DIRECTORIES:
        _mkdir_parents(root, dpath, uid, mode=mode)
    _mkdir_parents(root, '/Library/LaunchDaemons', 0, mode=0o755)
    var_jb_resolution = _ensure_var_jb_resolution(root)

    # Write rootless profile & fast-path helper script.
    scaffold_files = (
        (JB_PROFILE, _build_jb_profile_bytes(), 0o644),
        (JB_PROFILE_D, _build_jb_profile_d_bytes(), 0o644),
        (JB_BOOT_SCRIPT, _build_jb_boot_script_bytes(), 0o755),
    )
    for fpath, fdata, fmode in scaffold_files:
        root.write(fpath, fdata, uid=0, mode=fmode)
        if root.read(fpath) != fdata:
            raise ValueError(f'Rootless scaffold write verification failed: {fpath}')

    # Stage optional user-supplied open-source bootstrap contents.
    imported_files = []
    imported_symlinks = []
    if plan:
        for dpath in plan['directories']:
            _mkdir_parents(root, dpath, 0, mode=0o755)
        for fpath, meta in sorted(plan['files'].items()):
            _mkdir_parents(root, str(PurePosixPath(fpath).parent), 0, mode=0o755)
            root.write(fpath, meta['data'], uid=0, mode=meta['mode'])
            if root.read(fpath) != meta['data']:
                raise ValueError(f'Bootstrap file write verification failed: {fpath}')
            imported_files.append(fpath)
        if plan['symlinks']:
            if not hasattr(root, 'symlink'):
                raise ValueError('Target root backend does not support symlinks required by bootstrap')
            for lpath, target in sorted(plan['symlinks'].items()):
                _mkdir_parents(root, str(PurePosixPath(lpath).parent), 0, mode=0o755)
                root.symlink(target, lpath, uid=0)
                imported_symlinks.append({'path': lpath, 'target': target})

    # Stage opt-in SSH template when dropbear/sshd is present in bootstrap.
    ssh_template_info = None
    if detected_ssh is not None:
        ssh_kind, ssh_path = detected_ssh
        ssh_conf_bytes = _build_jb_ssh_conf_bytes(ssh_kind)
        root.write(JB_SSH_CONF, ssh_conf_bytes, uid=0, mode=0o644)
        ssh_plist_xml = plistlib.dumps(_build_jb_ssh_plist(ssh_kind, ssh_path), fmt=plistlib.FMT_XML, sort_keys=True)
        root.write(JB_SSH_PLIST, ssh_plist_xml, uid=0, mode=0o644)
        if root.read(JB_SSH_PLIST) != ssh_plist_xml:
            raise ValueError('SSH LaunchDaemon template write verification failed')
        ssh_template_info = {
            'implementation': ssh_kind,
            'binary': ssh_path,
            'config_path': JB_SSH_CONF,
            'launchd_plist': JB_SSH_PLIST,
            'enabled_by_default': False,
        }

    # Write /Library/LaunchDaemons/org.giulia.jb-boot.plist (XML) and update launchd cache if active.
    root.write(JB_BOOT_PLIST, jb_boot_xml, uid=0, mode=0o644)
    if root.read(JB_BOOT_PLIST) != jb_boot_xml:
        raise ValueError('org.giulia.jb-boot.plist write verification failed')

    launchd_change = None
    if jb_boot_active:
        jobs[JB_BOOT_PLIST] = jb_boot_job
        launchd_new = plistlib.dumps(launchd, fmt=plistlib.FMT_BINARY, sort_keys=False)
        root.write(LAUNCHD, launchd_new)
        if root.read(LAUNCHD) != launchd_new:
            raise ValueError('launchd.plist jb-boot registration verification failed')
        launchd_change = {
            'path': LAUNCHD,
            'before_sha256': hashlib.sha256(launchd_raw).hexdigest(),
            'after_sha256': hashlib.sha256(launchd_new).hexdigest(),
        }

    manifest = build_jb_manifest(
        macho_inventory,
        der_only_warnings=(plan['der_only_entitlement_warnings'] if plan else ()),
    )
    manifest_bytes = (json.dumps(manifest, indent=2) + '\n').encode('utf-8')
    root.write(JB_MANIFEST_PATH, manifest_bytes, uid=0, mode=0o644)
    if root.read(JB_MANIFEST_PATH) != manifest_bytes:
        raise ValueError('giulia-jb-manifest.json write verification failed')

    return {
        'jb_rootless': True,
        'jb_rootless_details': {
            'prefix': JB_ROOT,
            'var_jb_resolution': var_jb_resolution,
            'directories': [d for d, _, _ in JB_DIRECTORIES],
            'jb_boot_plist': JB_BOOT_PLIST,
            'jb_boot_active': jb_boot_active,
            'jb_boot_entrypoint': boot_entrypoint,
            'launchd_registered': jb_boot_active,
            'launchd_change': launchd_change,
            'bootstrap_source': str(bootstrap) if bootstrap else None,
            'imported_file_count': len(imported_files),
            'imported_symlink_count': len(imported_symlinks),
            'macho_binary_count': len(macho_inventory),
            'unique_cdhashes': manifest['unique_cdhashes'],
            'der_only_entitlement_warnings': manifest['der_only_entitlement_warnings'],
            'manifest_path': JB_MANIFEST_PATH,
            'manifest_sha256': hashlib.sha256(manifest_bytes).hexdigest(),
            'ssh_template': ssh_template_info,
            'hardware_verified': False,
        },
        'jb_trust_manifest': manifest,
    }


# ---------------------------------------------------------------------------
# Public API 3: Read-only CJK fonts & Pinyin asset verification
# ---------------------------------------------------------------------------


def audit_cjk_assets(root):
    """Read-only verification of 20H392 Simplified Chinese fonts & Pinyin assets."""
    present = []
    missing = []
    for asset in CJK_REQUIRED_ASSETS:
        if root.exists(asset):
            present.append(asset)
        else:
            missing.append(asset)
    return {
        'checked': len(CJK_REQUIRED_ASSETS),
        'present': present,
        'missing': missing,
        'complete': len(missing) == 0,
    }
