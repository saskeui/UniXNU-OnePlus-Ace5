"""Unit tests for Wave 4B: Files.app HFSX compatibility, rootless /var/jb,
GiuliaAMFI v2 trust-cache manifest registration, and CJK rootfs verification."""
import copy
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import plistlib
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
sys.path.insert(0, str(SCRIPTS))

from ios16_jb_rootfs import (
    CJK_REQUIRED_ASSETS,
    DOCUMENTS_APP_PREFS,
    FILEPROVIDER_PREFS,
    FILES_FEATUREFLAG_OVERRIDES,
    FILES_JETSAM_BUMPS,
    FILES_MOBILE_DIRECTORIES,
    FILES_PREFERENCES,
    FILES_REQUIRED_DAEMONS,
    JB_BOOT_PLIST,
    JB_BOOT_SCRIPT,
    JB_DIRECTORIES,
    JB_MANIFEST_PATH,
    JB_PROFILE,
    JB_ROOT,
    JB_SSH_CONF,
    JB_SSH_PLIST,
    LOCALSTORAGE_APPEX_INFO,
    LOCALSTORAGE_PREFS,
    STAGED_FILES_INFO,
    audit_cjk_assets,
    inspect_arm64_macho,
    prepare_files_compat,
    prepare_jb_rootless,
)
from ios16_perf_compat import (
    ACCESSIBILITY,
    GLOBAL_PREFERENCES,
    JETSAM_PLISTS,
    ZH_CN_GLOBAL_PREFS,
)
from ios16_root_layout import VERSION
from ios16_startup_compat import JOBS, LAUNCHD, MEDIA, VIRTUAL_AUDIO
from ios16_trust_catalog import build_v2_module, code_hash_entries, modules

_rebuild_spec = importlib.util.spec_from_file_location('ios16_userdata_rebuild', SCRIPTS / 'rebuild-ios16-userdata.py')
rebuild = importlib.util.module_from_spec(_rebuild_spec)
_rebuild_spec.loader.exec_module(rebuild)

_tc_spec = importlib.util.spec_from_file_location('ios16_make_trust_catalog', SCRIPTS / 'make-ios16-trust-catalog.py')
make_tc = importlib.util.module_from_spec(_tc_spec)
_tc_spec.loader.exec_module(make_tc)


def make_arm64_macho(
    *,
    filetype=2,
    subtype=0,
    platform=2,
    signed=True,
    hash_type=2,
    ident=b'org.giulia.test',
    xml_entitlements=False,
    der_entitlements=False,
    fat=False,
):
    """Build a minimal structurally valid ARM64 Mach-O with optional CodeSignature."""
    # LC_BUILD_VERSION (0x32): cmd, cmdsize(24), platform, minos, sdk, ntools(0)
    lc_build = struct.pack('<IIIIII', 0x32, 24, platform, 0x00100700, 0x00100700, 0)
    code_payload = b'\x1f\x20\x03\xd5' * 16  # 64 bytes of ARM64 NOPs

    if not signed:
        header = struct.pack('<IIIIIIII', 0xfeedfacf, 0x100000c, subtype, filetype, 1, len(lc_build), 0, 0)
        thin = header + lc_build + code_payload
    else:
        blobs = []
        # Build CodeDirectory blob (CSMAGIC_CODEDIRECTORY = 0xfade0c02, >= 44 bytes;
        # hashType sits at byte 37 of the blob, i.e. byte 29 after the 8-byte header).
        cd_body = bytearray(44)
        cd_body[29] = hash_type
        cd_body.extend(ident + b'\x00')
        cd_blob = struct.pack('>II', 0xfade0c02, 8 + len(cd_body)) + bytes(cd_body)
        blobs.append((0, cd_blob))
        if xml_entitlements:
            xml = plistlib.dumps({'platform-application': True}, fmt=plistlib.FMT_XML)
            blobs.append((5, struct.pack('>II', 0xfade7171, 8 + len(xml)) + xml))
        if der_entitlements:
            der = b'\x30\x03\x01\x01\xff'
            blobs.append((7, struct.pack('>II', 0xfade7172, 8 + len(der)) + der))

        index_size = 12 + 8 * len(blobs)
        offset = index_size
        index_entries = []
        for slot, blob in blobs:
            index_entries.append(struct.pack('>II', slot, offset))
            offset += len(blob)
        superblob = struct.pack('>III', 0xfade0cc0, offset, len(blobs)) + b''.join(index_entries) + b''.join(b for _, b in blobs)

        lc_size = len(lc_build) + 16
        sig_offset = 32 + lc_size + len(code_payload)
        lc_codesig = struct.pack('<IIII', 0x1d, 16, sig_offset, len(superblob))
        header = struct.pack('<IIIIIIII', 0xfeedfacf, 0x100000c, subtype, filetype, 2, lc_size, 0, 0)
        thin = header + lc_build + lc_codesig + code_payload + superblob

    if not fat:
        return thin
    fat_header = struct.pack('>II', 0xcafebabe, 1)
    fat_arch = struct.pack('>IIIII', 0x100000c, subtype, 4096, len(thin), 12)
    pad = b'\x00' * (4096 - len(fat_header) - len(fat_arch))
    return fat_header + fat_arch + pad + thin


class FakeRoot:
    def __init__(self, *, var_is_symlink=True, with_cjk=True, existing_prefs=None):
        daemons = {
            **{job: {'Label': 'com.apple.CommCenter', 'KeepAlive': True} for job in JOBS},
            '/System/Library/LaunchDaemons/com.apple.FileProvider.plist': {
                'Label': 'com.apple.FileProvider',
                'Program': '/System/Library/Frameworks/FileProvider.framework/Support/fileproviderd',
                'UserName': 'mobile',
            },
            '/System/Library/LaunchDaemons/com.apple.FileCoordination.plist': {
                'Label': 'com.apple.FileCoordination',
                'Program': '/usr/sbin/filecoordinationd',
            },
            '/System/Library/LaunchDaemons/com.apple.fseventsd.plist': {
                'Label': 'com.apple.fseventsd',
                'RunAtLoad': True,
                'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.sharingd.plist': {
                'Label': 'com.apple.sharingd',
                'RunAtLoad': True,
                'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.pasteboard.pasted.plist': {
                'Label': 'com.apple.pasteboard.pasted',
            },
            '/System/Library/LaunchDaemons/com.apple.quicklook.ThumbnailsAgent.plist': {
                'Label': 'com.apple.quicklook.ThumbnailsAgent',
            },
            '/System/Library/LaunchDaemons/com.apple.pluginkit.pkd.plist': {
                'Label': 'com.apple.pluginkit.pkd',
            },
            '/System/Library/LaunchDaemons/com.apple.filesystems.apfs_iosd.plist': {
                'Label': 'com.apple.filesystems.apfs_iosd',
                'LaunchEvents': {'com.apple.xpc.activity': {'apfs': {}}},
            },
            '/System/Library/LaunchDaemons/com.apple.SpringBoard.plist': {
                'Label': 'com.apple.SpringBoard',
                'RunAtLoad': True,
                'KeepAlive': True,
            },
            '/System/Library/LaunchDaemons/com.apple.bluetoothd.plist': {
                'Label': 'com.apple.bluetoothd',
                'RunAtLoad': True,
                'KeepAlive': True,
            },
        }
        self.data = {
            VERSION: plistlib.dumps({'ProductBuildVersion': '20H392', 'ProductVersion': '16.7.16'}),
            VIRTUAL_AUDIO: b'virtual audio plugin',
            LAUNCHD: plistlib.dumps({'LaunchDaemons': daemons}),
            JETSAM_PLISTS[0]: plistlib.dumps({
                'Version4': {
                    'Daemon': {
                        'Override': {
                            'com.apple.SpringBoard': {'ActiveSoftMemoryLimit': 330, 'InactiveSoftMemoryLimit': 260},
                            'com.apple.backboardd': {'ActiveSoftMemoryLimit': 128, 'InactiveSoftMemoryLimit': 96},
                            'com.apple.lsd': {'ActiveSoftMemoryLimit': 16, 'InactiveHardMemoryLimit': 12},
                            'com.apple.containermanagerd': {'ActiveSoftMemoryLimit': 12},
                            'com.apple.FileProvider': {'ActiveSoftMemoryLimit': 12, 'InactiveHardMemoryLimit': 12},
                            'com.apple.fseventsd': {'ActiveSoftMemoryLimit': 8, 'InactiveHardMemoryLimit': 8},
                            'com.apple.sharingd': {'ActiveSoftMemoryLimit': 36, 'InactiveHardMemoryLimit': 36},
                            'com.apple.pluginkit.pkd': {'ActiveSoftMemoryLimit': 15, 'InactiveHardMemoryLimit': 15},
                        }
                    }
                }
            }),
            STAGED_FILES_INFO: plistlib.dumps({'CFBundleIdentifier': 'com.apple.DocumentsApp'}),
            LOCALSTORAGE_APPEX_INFO: plistlib.dumps({'CFBundleIdentifier': 'com.apple.FileProvider.LocalStorage'}),
        }
        for variant in ('D22', 'D221', 'Default'):
            self.data[MEDIA.format(variant)] = plistlib.dumps({'StartWirelessDisplayServer': True})
        if with_cjk:
            for asset in CJK_REQUIRED_ASSETS:
                self.data[asset] = b'cjk-asset'
        if existing_prefs:
            for path, value in existing_prefs.items():
                self.data[path] = plistlib.dumps(value, fmt=plistlib.FMT_BINARY)
        self.dirs = {'/private', '/private/var', '/private/var/mobile', '/private/var/preferences', '/Library', '/Library/LaunchDaemons'}
        self.dir_meta = {}
        self.metadata = {}
        self.symlinks = {'/var': 'private/var'} if var_is_symlink else {}
        if not var_is_symlink:
            self.dirs.add('/var')
        self.mutations = []

    def exists(self, path):
        return path in self.data or path in self.dirs or path in self.symlinks

    def is_symlink(self, path):
        return path in self.symlinks

    def readlink(self, path):
        return self.symlinks[path]

    def read(self, path):
        return self.data[path]

    def directory(self, path, uid, mode=0o755):
        if path in self.dirs:
            return
        self.mutations.append(('directory', path, uid, mode))
        self.dirs.add(path)
        self.dir_meta[path] = (uid, mode)

    def write(self, path, data, uid=0, mode=0o644):
        self.mutations.append(('write', path, uid, mode))
        self.data[path] = data
        self.metadata[path] = (uid, mode)

    def symlink(self, target, link_name, uid=0):
        if link_name in self.symlinks:
            if self.symlinks[link_name] == target:
                return
            raise ValueError('Symlink target mismatch')
        if link_name in self.data or link_name in self.dirs:
            raise ValueError('Symlink destination exists')
        self.mutations.append(('symlink', link_name, target, uid))
        self.symlinks[link_name] = target

    def move(self, src, dst):
        self.mutations.append(('move', src, dst))
        self.data[dst] = self.data.pop(src)


class NoAccessRoot:
    def __getattr__(self, name):
        raise AssertionError(f'Disabled feature accessed root.{name}')


class FilesCompatTests(unittest.TestCase):
    def test_disabled_does_not_access_root(self):
        self.assertEqual(prepare_files_compat(NoAccessRoot(), enabled=False), {'files_compat': False})

    def test_files_compat_dirs_prefs_featureflags_jetsam_and_idempotency(self):
        root = FakeRoot(existing_prefs={
            DOCUMENTS_APP_PREFS: {'KeepExistingKey': 'yes'},
        })
        report1 = prepare_files_compat(root, enabled=True)
        self.assertTrue(report1['files_compat'])
        details = report1['files_compat_details']
        self.assertTrue(details['staged_files_app_present'])
        self.assertTrue(details['local_storage_appex_present'])
        self.assertEqual(set(details['verified_daemons']), set(FILES_REQUIRED_DAEMONS))
        self.assertEqual(details['throttled_apfs_daemons'], ['com.apple.filesystems.apfs_iosd'])

        for dpath in FILES_MOBILE_DIRECTORIES:
            self.assertIn(dpath, root.dirs)
            self.assertEqual(root.dir_meta[dpath], (501, 0o755))

        # Preferences merged non-destructively with 501:501 0600 ownership
        doc_prefs = plistlib.loads(root.read(DOCUMENTS_APP_PREFS))
        self.assertEqual(doc_prefs['KeepExistingKey'], 'yes')
        self.assertTrue(doc_prefs['ShowFilenameExtensionsKey'])
        self.assertFalse(doc_prefs['UseDSEnumForLocalStorage'])
        self.assertEqual(root.metadata[DOCUMENTS_APP_PREFS], (501, 0o600))

        fp_prefs = plistlib.loads(root.read(FILEPROVIDER_PREFS))
        self.assertFalse(fp_prefs['FPICloudDriveOnFPFSEnabled'])
        self.assertEqual(root.metadata[FILEPROVIDER_PREFS], (501, 0o600))

        ls_prefs = plistlib.loads(root.read(LOCALSTORAGE_PREFS))
        self.assertTrue(ls_prefs['showsAppContainers'])
        self.assertEqual(root.metadata[LOCALSTORAGE_PREFS], (501, 0o600))

        # Non-destructive XML FeatureFlags overrides disable APFS-only flags on HFSX
        for fpath, expected in FILES_FEATUREFLAG_OVERRIDES.items():
            raw = root.read(fpath)
            self.assertTrue(raw.startswith(b'<?xml'))
            self.assertEqual(plistlib.loads(raw), expected)
            self.assertEqual(root.metadata[fpath], (0, 0o644))

        # APFS daemon throttled; required Files/ShareSheet daemons untouched
        jobs = plistlib.loads(root.read(LAUNCHD))['LaunchDaemons']
        apfs = jobs['/System/Library/LaunchDaemons/com.apple.filesystems.apfs_iosd.plist']
        self.assertFalse(apfs['RunAtLoad'])
        self.assertNotIn('LaunchEvents', apfs)
        self.assertEqual(apfs['ThrottleInterval'], 300)
        self.assertTrue(jobs['/System/Library/LaunchDaemons/com.apple.sharingd.plist']['KeepAlive'])

        # Jetsam headroom raised
        ov = plistlib.loads(root.read(JETSAM_PLISTS[0]))['Version4']['Daemon']['Override']
        for dname, bumps in FILES_JETSAM_BUMPS.items():
            for k, v in bumps.items():
                self.assertEqual(ov[dname][k], v)

        # Idempotency check
        snapshot = copy.deepcopy(root.data)
        report2 = prepare_files_compat(root, enabled=True)
        self.assertTrue(report2['files_compat'])
        self.assertEqual(root.data, snapshot)

    def test_missing_or_disabled_required_daemon_fails_before_mutations(self):
        for mode in ('missing', 'disabled'):
            with self.subTest(mode=mode):
                root = FakeRoot()
                lp = plistlib.loads(root.read(LAUNCHD))
                key = '/System/Library/LaunchDaemons/com.apple.FileProvider.plist'
                if mode == 'missing':
                    del lp['LaunchDaemons'][key]
                else:
                    lp['LaunchDaemons'][key]['Disabled'] = True
                root.data[LAUNCHD] = plistlib.dumps(lp)
                before = copy.deepcopy(root.data)
                with self.assertRaisesRegex(ValueError, 'FileProvider'):
                    prepare_files_compat(root, enabled=True)
                self.assertEqual(root.data, before)
                self.assertEqual(root.mutations, [])


class JBRootlessTests(unittest.TestCase):
    def test_disabled_does_not_access_root(self):
        self.assertEqual(prepare_jb_rootless(NoAccessRoot(), enabled=False), {'jb_rootless': False})

    def test_scaffold_only_via_existing_var_symlink_is_safe_noop_and_idempotent(self):
        root = FakeRoot(var_is_symlink=True)
        before_launchd = root.read(LAUNCHD)
        report = prepare_jb_rootless(root, enabled=True, bootstrap=None)
        self.assertTrue(report['jb_rootless'])
        details = report['jb_rootless_details']
        self.assertEqual(details['var_jb_resolution']['mode'], 'via_existing_var_symlink')
        self.assertNotIn('/var/jb', root.symlinks)  # Never create a self-loop under /var -> private/var
        self.assertFalse(details['jb_boot_active'])
        self.assertFalse(details['launchd_registered'])
        self.assertEqual(root.read(LAUNCHD), before_launchd)

        for dpath, uid, mode in JB_DIRECTORIES:
            self.assertIn(dpath, root.dirs)
            self.assertEqual(root.dir_meta[dpath], (uid, mode))
        self.assertEqual(root.dir_meta[JB_ROOT + '/var/tmp'], (0, 0o1777))

        # org.giulia.jb-boot.plist is valid XML and Disabled=True safe no-op
        plist_raw = root.read(JB_BOOT_PLIST)
        self.assertTrue(plist_raw.startswith(b'<?xml'))
        plist_obj = plistlib.loads(plist_raw)
        self.assertEqual(plist_obj['Label'], 'org.giulia.jb-boot')
        self.assertTrue(plist_obj['Disabled'])
        self.assertFalse(plist_obj['RunAtLoad'])
        self.assertFalse(plist_obj['KeepAlive'])
        self.assertEqual(root.metadata[JB_BOOT_PLIST], (0, 0o644))
        self.assertEqual(root.metadata[JB_BOOT_SCRIPT], (0, 0o755))
        self.assertEqual(root.metadata[JB_PROFILE], (0, 0o644))

        # Manifest is valid schema 1 with 0 binaries
        manifest = json.loads(root.read(JB_MANIFEST_PATH).decode('utf-8'))
        self.assertEqual(manifest['schema'], 1)
        self.assertEqual(manifest['purpose'], 'giulia-jb-rootless')
        self.assertEqual(manifest['unique_cdhashes'], 0)

        # Idempotency
        snapshot = copy.deepcopy(root.data)
        prepare_jb_rootless(root, enabled=True, bootstrap=None)
        self.assertEqual(root.data, snapshot)

    def test_scaffold_creates_var_jb_symlink_when_var_is_directory(self):
        root = FakeRoot(var_is_symlink=False)
        report = prepare_jb_rootless(root, enabled=True, bootstrap=None)
        self.assertEqual(report['jb_rootless_details']['var_jb_resolution']['mode'], 'direct_symlink')
        self.assertEqual(root.symlinks['/var/jb'], JB_ROOT)
        # Re-run stays idempotent
        prepare_jb_rootless(root, enabled=True, bootstrap=None)
        self.assertEqual(root.symlinks['/var/jb'], JB_ROOT)

    def _build_sample_bootstrap_tar(self, tar_path):
        bash = make_arm64_macho(filetype=2, platform=2, ident=b'org.gnu.bash', xml_entitlements=True)
        dylib = make_arm64_macho(filetype=6, platform=2, ident=b'org.gnu.libreadline', fat=True)
        dropbear = make_arm64_macho(filetype=2, platform=2, ident=b'ucc.dropbear', der_entitlements=True)
        motd = b'Welcome to UniXNU Ace 5 /var/jb\n'

        with tarfile.open(tar_path, 'w:gz') as tf:
            for rel, payload, mode in (
                ('var/jb/usr/bin/bash', bash, 0o755),
                ('var/jb/usr/lib/libreadline.dylib', dylib, 0o755),
                ('var/jb/usr/sbin/dropbear', dropbear, 0o755),
                ('var/jb/etc/motd', motd, 0o644),
            ):
                ti = tarfile.TarInfo(rel)
                ti.size = len(payload)
                ti.mode = mode
                tf.addfile(ti, io.BytesIO(payload))
            sym = tarfile.TarInfo('var/jb/usr/bin/sh')
            sym.type = tarfile.SYMTYPE
            sym.linkname = 'bash'
            tf.addfile(sym)
        return {'bash': bash, 'dylib': dylib, 'dropbear': dropbear}

    def test_bootstrap_tar_import_manifest_launchd_ssh_and_v2_trust_cache(self):
        with tempfile.TemporaryDirectory() as td:
            tar_path = Path(td) / 'procursus-mini.tar.gz'
            bins = self._build_sample_bootstrap_tar(tar_path)

            root = FakeRoot(var_is_symlink=True)
            report = prepare_jb_rootless(root, enabled=True, bootstrap=tar_path)
            details = report['jb_rootless_details']
            self.assertTrue(details['jb_boot_active'])
            self.assertTrue(details['launchd_registered'])
            self.assertEqual(details['jb_boot_entrypoint'], '/var/jb/usr/bin/sh')
            self.assertEqual(details['macho_binary_count'], 3)
            self.assertEqual(details['unique_cdhashes'], 3)
            self.assertEqual(details['imported_symlink_count'], 1)
            self.assertEqual(root.symlinks['/private/var/jb/usr/bin/sh'], 'bash')
            self.assertEqual(root.metadata['/private/var/jb/usr/bin/bash'], (0, 0o755))
            self.assertEqual(root.metadata['/private/var/jb/etc/motd'], (0, 0o644))

            # DER-only entitlement warning caught for dropbear; XML-entitled bash is clean
            self.assertEqual(details['der_only_entitlement_warnings'], ['/private/var/jb/usr/sbin/dropbear'])

            # org.giulia.jb-boot.plist is active XML and registered in launchd.plist
            jb_job = plistlib.loads(root.read(JB_BOOT_PLIST))
            self.assertFalse(jb_job['Disabled'])
            self.assertTrue(jb_job['RunAtLoad'])
            self.assertEqual(jb_job['ProgramArguments'], ['/var/jb/usr/bin/sh', '/var/jb/etc/jb-boot.sh'])
            jobs = plistlib.loads(root.read(LAUNCHD))['LaunchDaemons']
            self.assertEqual(jobs[JB_BOOT_PLIST], jb_job)

            # Opt-in SSH template staged (disabled by default)
            self.assertIsNotNone(details['ssh_template'])
            self.assertEqual(details['ssh_template']['implementation'], 'dropbear')
            self.assertFalse(details['ssh_template']['enabled_by_default'])
            ssh_plist = plistlib.loads(root.read(JB_SSH_PLIST))
            self.assertTrue(ssh_plist['Disabled'])
            self.assertIn(b'en0 en1', root.read(JB_SSH_CONF))

            # Export manifest via standalone prepare-ios16-jb-bootstrap.py CLI and verify trust-cache append
            cli_manifest = Path(td) / 'jb-trust-manifest.json'
            proc = subprocess.run(
                [sys.executable, str(SCRIPTS / 'prepare-ios16-jb-bootstrap.py'),
                 '--source', str(tar_path), '--manifest', str(cli_manifest)],
                check=True, capture_output=True, text=True,
            )
            cli_out = json.loads(proc.stdout)
            self.assertEqual(cli_out['macho_binaries'], 3)
            self.assertEqual(cli_out['unique_cdhashes'], 3)
            self.assertEqual(json.loads(cli_manifest.read_text()), report['jb_trust_manifest'])

            # Append as a 4th Apple v2 trust-cache module and validate exact giulia_trust_catalog.h layout
            official_hash = b'\x11' * 20
            official_mod = build_v2_module([(official_hash, 2)])
            payloads = [official_mod]
            sources = [{'component': 'StaticTrustCache', 'entries': 1}]
            jb_tc_info = make_tc.append_jb_trust_module(payloads, sources, {official_hash}, cli_manifest)
            self.assertEqual(jb_tc_info['jb_added_hashes'], 3)
            self.assertEqual(len(payloads), 2)
            self.assertEqual(sources[1]['component'], 'GiuliaRootlessJBTrustCache')

            offset = 4 + 4 * len(payloads)
            offsets = []
            for p in payloads:
                offsets.append(offset)
                offset += len(p)
            bundle = struct.pack('<I' + 'I' * len(offsets), len(offsets), *offsets) + b''.join(payloads)
            parsed = modules(bundle)
            self.assertEqual(len(parsed), 2)
            all_hashes = {h for m in parsed for h in m['hashes']}
            for raw_bin in bins.values():
                for entry in code_hash_entries(raw_bin):
                    self.assertIn(entry['cdhash'], all_hashes)

            # Deduplicating: re-appending when all hashes are already present adds 0 modules
            payloads2 = [official_mod]
            sources2 = [{'component': 'StaticTrustCache', 'entries': 1}]
            jb_tc_info2 = make_tc.append_jb_trust_module(payloads2, sources2, all_hashes, cli_manifest)
            self.assertEqual(jb_tc_info2['jb_added_hashes'], 0)
            self.assertEqual(len(payloads2), 1)

    def test_bootstrap_directory_import(self):
        with tempfile.TemporaryDirectory() as td:
            bdir = Path(td) / 'bootstrap'
            (bdir / 'usr' / 'libexec').mkdir(parents=True)
            jb_boot_bin = make_arm64_macho(filetype=2, platform=2, ident=b'org.giulia.jb-boot', xml_entitlements=True)
            (bdir / 'usr' / 'libexec' / 'jb-boot').write_bytes(jb_boot_bin)
            root = FakeRoot(var_is_symlink=True)
            report = prepare_jb_rootless(root, enabled=True, bootstrap=bdir)
            self.assertTrue(report['jb_rootless_details']['jb_boot_active'])
            self.assertEqual(report['jb_rootless_details']['jb_boot_entrypoint'], '/var/jb/usr/libexec/jb-boot')
            self.assertEqual(plistlib.loads(root.read(JB_BOOT_PLIST))['ProgramArguments'], ['/var/jb/usr/libexec/jb-boot'])

    def test_rejects_unsigned_arm64e_macos_traversal_and_symlink_escape_before_mutations(self):
        cases = (
            ('unsigned', make_arm64_macho(signed=False)),
            ('arm64e', make_arm64_macho(subtype=2)),
            ('macos', make_arm64_macho(platform=1)),
        )
        for label, payload in cases:
            with self.subTest(case=label):
                with tempfile.TemporaryDirectory() as td:
                    bdir = Path(td) / 'bad'
                    (bdir / 'usr' / 'bin').mkdir(parents=True)
                    (bdir / 'usr' / 'bin' / 'tool').write_bytes(payload)
                    root = FakeRoot()
                    before = copy.deepcopy(root.data)
                    with self.assertRaises(ValueError):
                        prepare_jb_rootless(root, enabled=True, bootstrap=bdir)
                    self.assertEqual(root.data, before)
                    self.assertEqual(root.mutations, [])

        # Path traversal and symlink escape in tar archive
        for bad_case in ('traversal', 'symlink_escape'):
            with self.subTest(case=bad_case):
                with tempfile.TemporaryDirectory() as td:
                    tar_path = Path(td) / 'bad.tar'
                    with tarfile.open(tar_path, 'w') as tf:
                        if bad_case == 'traversal':
                            ti = tarfile.TarInfo('var/jb/../../etc/evil')
                            ti.size = 4
                            tf.addfile(ti, io.BytesIO(b'evil'))
                        else:
                            sym = tarfile.TarInfo('var/jb/usr/bin/escape')
                            sym.type = tarfile.SYMTYPE
                            sym.linkname = '../../../../../etc/passwd'
                            tf.addfile(sym)
                    root = FakeRoot()
                    before = copy.deepcopy(root.data)
                    with self.assertRaises(ValueError):
                        prepare_jb_rootless(root, enabled=True, bootstrap=tar_path)
                    self.assertEqual(root.data, before)
                    self.assertEqual(root.mutations, [])

    def test_load_jb_manifest_rejects_outside_prefix(self):
        with tempfile.TemporaryDirectory() as td:
            bad_manifest = Path(td) / 'bad.json'
            bad_manifest.write_text(json.dumps({
                'schema': 1,
                'purpose': 'giulia-jb-rootless',
                'build': '20H392',
                'prefix': '/private/var/jb',
                'files': {
                    '/usr/bin/hijack': {
                        'sha256': 'a' * 64,
                        'cdhash_entries': [{'cdhash': 'b' * 40, 'hash_type': 2}],
                    }
                },
            }))
            with self.assertRaisesRegex(ValueError, 'outside /private/var/jb'):
                make_tc.load_jb_manifest(bad_manifest)


class CJKAndFullIntegrationTests(unittest.TestCase):
    def test_cjk_audit_reports_complete_and_missing_read_only(self):
        full_root = FakeRoot(with_cjk=True)
        res_full = audit_cjk_assets(full_root)
        self.assertTrue(res_full['complete'])
        self.assertEqual(res_full['checked'], len(CJK_REQUIRED_ASSETS))
        self.assertEqual(res_full['missing'], [])
        self.assertEqual(full_root.mutations, [])

        partial_root = FakeRoot(with_cjk=False)
        res_partial = audit_cjk_assets(partial_root)
        self.assertFalse(res_partial['complete'])
        self.assertEqual(len(res_partial['missing']), len(CJK_REQUIRED_ASSETS))

    def test_full_wave4b_prepare_root_integration_preserves_zh_cn_and_no_activation_or_drm(self):
        with tempfile.TemporaryDirectory() as td:
            bdir = Path(td) / 'boot'
            (bdir / 'usr' / 'bin').mkdir(parents=True)
            (bdir / 'usr' / 'bin' / 'bash').write_bytes(
                make_arm64_macho(filetype=2, platform=2, ident=b'org.gnu.bash', xml_entitlements=True)
            )
            root = FakeRoot(var_is_symlink=True, with_cjk=True)
            report = rebuild.prepare_root(
                root, '20H392',
                startup_compat=True,
                migration_baseline=True,
                full_boot_log=False,
                skip_setup=True,
                perf_compat=True,
                zh_cn=True,
                files_compat=True,
                jb_rootless=True,
                jb_bootstrap=bdir,
            )
            self.assertTrue(report['perf_compat'])
            self.assertTrue(report['zh_cn'])
            self.assertTrue(report['files_compat'])
            self.assertTrue(report['jb_rootless'])
            self.assertTrue(report['cjk_assets']['complete'])
            self.assertFalse(report['activation_state_seeded'])

            # --zh-cn non-regression
            self.assertEqual(plistlib.loads(root.read(GLOBAL_PREFERENCES)), ZH_CN_GLOBAL_PREFS)
            self.assertEqual(root.metadata[GLOBAL_PREFERENCES], (501, 0o600))
            self.assertTrue(root.exists(ACCESSIBILITY))

            # No activation/data_ark or DRM files touched
            self.assertFalse(any('data_ark.plist' in p for p in root.data))
            self.assertEqual(report['jb_trust_manifest']['unique_cdhashes'], 1)
            self.assertTrue(report['jb_rootless_details']['jb_boot_active'])

            # Ensure jb_bootstrap without jb_rootless=True is rejected
            with self.assertRaises(ValueError):
                rebuild.prepare_root(FakeRoot(), '20H392', jb_rootless=False, jb_bootstrap=bdir)

    def test_inspect_arm64_macho_fat_and_thin(self):
        rec = inspect_arm64_macho(make_arm64_macho(fat=True, xml_entitlements=True))
        self.assertEqual(rec['filetype'], 2)
        self.assertEqual(rec['platform'], 2)
        self.assertEqual(len(rec['cdhashes']), 1)
        self.assertTrue(rec['has_xml_entitlements'])
        self.assertFalse(rec['has_der_entitlements'])

    def test_v2_trust_cache_module_matches_giulia_trust_catalog_c_abi(self):
        h1 = bytes.fromhex('aa' * 20)
        h2 = bytes.fromhex('11' * 20)
        h3 = bytes.fromhex('ff' * 20)
        mod = build_v2_module([(h1, 2), (h2, 1), (h3, 4), (h1, 2)])
        # Verify exact Apple v2 header + sorted 24-byte entries expected by giulia_trust_catalog.h
        version, uuid_bytes, count = struct.unpack_from('<I16sI', mod, 0)
        self.assertEqual(version, 2)
        self.assertEqual(len(uuid_bytes), 16)
        self.assertEqual(count, 3)
        self.assertEqual(len(mod), 24 + 24 * 3)
        decoded = []
        for i in range(count):
            off = 24 + i * 24
            cdhash = mod[off:off + 20]
            htype, flags, reserved = struct.unpack_from('<BBH', mod, off + 20)
            self.assertIn(htype, (1, 2, 3, 4))
            self.assertEqual(flags, 0)
            self.assertEqual(reserved, 0)
            decoded.append((cdhash, htype))
        self.assertEqual(decoded, [(h2, 1), (h1, 2), (h3, 4)])

    def test_cli_flags_exposed_on_rebuild_and_trust_catalog(self):
        p1 = subprocess.run(
            [sys.executable, str(SCRIPTS / 'rebuild-ios16-userdata.py'), '--help'],
            check=True, capture_output=True, text=True,
        )
        self.assertIn('--files-compat', p1.stdout)
        self.assertIn('--jb-rootless', p1.stdout)
        p2 = subprocess.run(
            [sys.executable, str(SCRIPTS / 'make-ios16-trust-catalog.py'), '--help'],
            check=True, capture_output=True, text=True,
        )
        self.assertIn('--jb-manifest', p2.stdout)

    def test_mounted_root_files_compat_and_jb_scaffold_roundtrip(self):
        from ios16_root_layout import MountedRoot
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            (base / 'System/Library/CoreServices').mkdir(parents=True)
            (base / 'System/Library/CoreServices/SystemVersion.plist').write_bytes(
                plistlib.dumps({'ProductBuildVersion': '20H392', 'ProductVersion': '16.7.16'})
            )
            (base / 'System/Library/xpc').mkdir(parents=True)
            daemons = {
                f'/System/Library/LaunchDaemons/{name}.plist': {'Label': name}
                for name in FILES_REQUIRED_DAEMONS
            }
            (base / 'System/Library/xpc/launchd.plist').write_bytes(
                plistlib.dumps({'LaunchDaemons': daemons})
            )
            (base / 'private/var/mobile').mkdir(parents=True)
            (base / 'private/var/preferences').mkdir(parents=True)
            (base / 'Library/LaunchDaemons').mkdir(parents=True)

            io_root = MountedRoot(base)
            chown_ctx = mock.patch('os.chown', lambda *a, **k: None) if hasattr(os, 'chown') else mock.MagicMock()
            with chown_ctx:
                r_files = prepare_files_compat(io_root, enabled=True)
                self.assertTrue(r_files['files_compat'])
                self.assertTrue((base / 'private/var/mobile/Documents').is_dir())
                self.assertTrue((base / 'private/var/mobile/Library/Mobile Documents').is_dir())
                self.assertTrue((base / 'private/var/preferences/FeatureFlags/Domain/GenerationalStorage.plist').is_file())
                self.assertEqual(
                    plistlib.loads((base / 'private/var/preferences/FeatureFlags/Domain/GenerationalStorage.plist').read_bytes()),
                    {'ApfsDocID': {'Enabled': False}},
                )

                # On Windows without Developer Mode, os.symlink may raise OSError(1314);
                # exercise MountedRoot jb scaffold when symlinks are supported.
                try:
                    (base / 'var').symlink_to('private/var')
                except OSError:
                    return
                r_jb = prepare_jb_rootless(io_root, enabled=True, bootstrap=None)
                self.assertTrue(r_jb['jb_rootless'])
                self.assertEqual(r_jb['jb_rootless_details']['var_jb_resolution']['mode'], 'via_existing_var_symlink')
                self.assertTrue((base / 'private/var/jb/usr/bin').is_dir())
                self.assertTrue((base / 'Library/LaunchDaemons/org.giulia.jb-boot.plist').is_file())


if __name__ == '__main__':
    unittest.main()
