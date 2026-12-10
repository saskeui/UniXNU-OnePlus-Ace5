"""Unit and stock-fixture tests for scripts/build-ace5-adsp-pack.py."""
import copy
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / 'scripts'
if str(SCRIPTS) not in sys.path:
    sys.path.insert(0, str(SCRIPTS))

from ios16_audio_firmware import ELF32, PHDR32, verify_firmware
from ios16_audio_pack import IMAGE_LIMITS, IMAGE_NAMES, MAGIC, build_pack

BUILDER_PATH = SCRIPTS / 'build-ace5-adsp-pack.py'
SPEC = importlib.util.spec_from_file_location('build_ace5_adsp_pack', BUILDER_PATH)
builder = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(builder)


def make_mdt(machine, entry, phdrs, hash_blob=b'H' * 16):
    hdr = ELF32.pack(
        b'\x7fELF\x01\x01\x01' + bytes(9),
        2, machine, 1, entry,
        ELF32.size, 0, 0,
        ELF32.size, PHDR32.size, len(phdrs),
        0, 0, 0,
    )
    return hdr + b''.join(PHDR32.pack(*p) for p in phdrs) + hash_blob


class Ace5AdspPackBuilderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.compiler = (
            os.environ.get('CC')
            or shutil.which('clang')
            or shutil.which('cc')
            or shutil.which('gcc')
        )
        cls.bin_dir = tempfile.TemporaryDirectory()
        cls.boot_bin = Path(cls.bin_dir.name) / ('audio-boot.exe' if os.name == 'nt' else 'audio-boot')
        if cls.compiler:
            subprocess.run(
                [cls.compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                 str(ROOT / 'tests/ios16_audio_boot.c'), '-o', str(cls.boot_bin)],
                check=True, capture_output=True, text=True,
            )

    @classmethod
    def tearDownClass(cls):
        cls.bin_dir.cleanup()

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.adsp_dir = Path(self.temp.name) / 'adsp'
        self.adsp_dir.mkdir()
        self.phdrs = {}
        self.hash_blobs = {}
        self.payloads = {
            'adsp_dtb.b01': b'DTB-PAYLOAD-01234567',
            'adsp.b01': (
                b'QC_IMAGE_VERSION_STRING=LPAIDSP.HT.1.0-TEST-LANAI-1\0'
                b'OEM_IMAGE_VERSION_STRING=ace5-test-build\0'
                b'IMAGE_VARIANT_STRING=lanai.adsp.prodQ\0'
            ),
        }
        for idx, name in enumerate(IMAGE_NAMES):
            _pas_id, base, _cap = IMAGE_LIMITS[idx]
            payload = self.payloads[name[:-4] + '.b01']
            count = 4 if idx else 3
            hdr_len = 52 + count * 32
            hblob = bytes([0xa0 + idx]) * 16
            entries = [
                (0, 0, 0, 0, hdr_len, 0, 0x07000000, 0),
                (1, 4096, base, base, len(payload), max(len(payload), 256), 0x08000005, 4096),
            ]
            if idx:
                # BSS-only segment (p_filesz = 0, p_memsz = 4096)
                entries.append((1, 8192, base + 4096, base + 4096, 0, 4096, 0x08000006, 4096))
            entries.append((0, 0, 0, 0, len(hblob), len(hblob), 0x02000000, 0))
            self.phdrs[name] = entries
            self.hash_blobs[name] = hblob
            mdt = make_mdt((1, 164)[idx], base, entries, hblob)
            (self.adsp_dir / name).write_bytes(mdt)
            (self.adsp_dir / (name[:-4] + '.b01')).write_bytes(payload)

    def check_with_c_loader(self, pack_bytes):
        if not self.compiler:
            self.skipTest('No C compiler available for independent gab_validate() check')
        pack_path = Path(self.temp.name) / 'check.gafw'
        pack_path.write_bytes(pack_bytes)
        return subprocess.run([str(self.boot_bin), str(pack_path)], capture_output=True, text=True)

    def test_build_pack_and_manifest_deterministic_and_c_valid(self):
        pack1, man1 = builder.build_ace5_adsp_pack(self.adsp_dir)
        pack2, man2 = builder.build_ace5_adsp_pack(self.adsp_dir)
        self.assertEqual(pack1, pack2)
        self.assertEqual(man1, man2)
        self.assertEqual(pack1[:8], MAGIC)
        self.assertEqual(man1['schema'], 1)
        self.assertEqual(man1['board'], 'giulia')
        self.assertEqual(man1['soc'], 'SM8650')
        self.assertEqual(man1['package']['bytes'], len(pack1))
        self.assertEqual(man1['package']['sha256'], hashlib.sha256(pack1).hexdigest())
        self.assertEqual(man1['package']['input_file_count'], 4)
        self.assertEqual(man1['package']['segment_count'], 3)
        self.assertEqual(man1['image_version']['QC_IMAGE_VERSION_STRING'], 'LPAIDSP.HT.1.0-TEST-LANAI-1')
        self.assertEqual(man1['image_version']['OEM_IMAGE_VERSION_STRING'], 'ace5-test-build')
        self.assertEqual(man1['image_version']['IMAGE_VARIANT_STRING'], 'lanai.adsp.prodQ')

        # Emitted manifest is directly compatible with repo verify_firmware() & build_pack().
        compat_manifest = {
            'images': [
                {'path': im['path'], 'pas_id': im['pas_id'], 'base': im['base'], 'bytes': im['capacity']}
                for im in man1['images']
            ],
            'files': man1['files'],
        }
        verified = verify_firmware(self.adsp_dir, compat_manifest)
        self.assertEqual(verified['file_count'], 4)
        self.assertEqual(build_pack(self.adsp_dir, compat_manifest), pack1)

        # Independent C gab_validate() parser must accept the built GAFWPK1 pack.
        res = self.check_with_c_loader(pack1)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn('3 segments, DTB span 4096, ADSP span 8192', res.stdout)

    def test_optional_split_duplicates_and_pd_sidecars(self):
        # Write exact b00 / b<hash> split duplicates matching compact .mdt + PD JSON sidecars.
        for name in IMAGE_NAMES:
            mdt = (self.adsp_dir / name).read_bytes()
            hdr_len = 52 + len(self.phdrs[name]) * 32
            hash_idx = len(self.phdrs[name]) - 1
            stem = name[:-4]
            (self.adsp_dir / f'{stem}.b00').write_bytes(mdt[:hdr_len])
            (self.adsp_dir / f'{stem}.b{hash_idx:02d}').write_bytes(mdt[hdr_len:])
        (self.adsp_dir / 'adspua.jsn').write_text(
            json.dumps({'sr_service': {'domain': 'msm', 'subdomain': 'adsp/audio_pd'}}),
            encoding='utf-8',
        )
        (self.adsp_dir / 'adspr.jsn').write_text(
            json.dumps({'sr_service': {'domain': 'msm', 'subdomain': 'adsp/root_pd'}}),
            encoding='utf-8',
        )

        pack, man = builder.build_ace5_adsp_pack(self.adsp_dir)
        self.assertEqual(man['package']['input_file_count'], 4)
        self.assertEqual(len(man['split_mdt_duplicates']), 4)
        self.assertTrue(all(d['matches_mdt'] for d in man['split_mdt_duplicates']))
        self.assertEqual([s['path'] for s in man['pd_sidecars']], ['adspr.jsn', 'adspua.jsn'])
        self.assertEqual(man['pd_sidecars'][1]['subdomain'], 'adsp/audio_pd')
        self.assertEqual(len(pack) % 4096, 0)

        # Corrupted split duplicate must be caught and rejected.
        bad_b00 = bytearray((self.adsp_dir / 'adsp.b00').read_bytes())
        bad_b00[-1] ^= 0xff
        (self.adsp_dir / 'adsp.b00').write_bytes(bytes(bad_b00))
        with self.assertRaisesRegex(ValueError, 'disagrees with compact'):
            builder.build_ace5_adsp_pack(self.adsp_dir)

    def test_rejects_out_of_bounds_overlap_bad_machine_and_missing_files(self):
        # 1. Missing payload file
        saved_b01 = (self.adsp_dir / 'adsp.b01').read_bytes()
        (self.adsp_dir / 'adsp.b01').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing firmware file'):
            builder.build_ace5_adsp_pack(self.adsp_dir)
        (self.adsp_dir / 'adsp.b01').write_bytes(saved_b01)

        # 2. Payload size mismatch vs p_filesz
        (self.adsp_dir / 'adsp.b01').write_bytes(saved_b01 + b'X')
        with self.assertRaisesRegex(ValueError, 'size mismatch'):
            builder.build_ace5_adsp_pack(self.adsp_dir)
        (self.adsp_dir / 'adsp.b01').write_bytes(saved_b01)

        # 3. PT_LOAD escaping PAS 36 carveout [0x9de80000..0x9df00000)
        dtb_orig = (self.adsp_dir / 'adsp_dtb.mdt').read_bytes()
        bad_dtb = copy.deepcopy(self.phdrs['adsp_dtb.mdt'])
        seg = list(bad_dtb[1])
        seg[3] = 0x9df00000  # escapes DTB carveout!
        bad_dtb[1] = tuple(seg)
        (self.adsp_dir / 'adsp_dtb.mdt').write_bytes(make_mdt(1, 0x9de80000, bad_dtb, self.hash_blobs['adsp_dtb.mdt']))
        with self.assertRaisesRegex(ValueError, 'escapes'):
            builder.build_ace5_adsp_pack(self.adsp_dir)
        (self.adsp_dir / 'adsp_dtb.mdt').write_bytes(dtb_orig)

        # 4. PT_LOAD escaping PAS 1 carveout [0x9df00000..0xa3180000)
        adsp_orig = (self.adsp_dir / 'adsp.mdt').read_bytes()
        bad_adsp = copy.deepcopy(self.phdrs['adsp.mdt'])
        seg = list(bad_adsp[2])
        seg[3] = 0xa3180000  # past carveout end!
        bad_adsp[2] = tuple(seg)
        (self.adsp_dir / 'adsp.mdt').write_bytes(make_mdt(164, 0x9df00000, bad_adsp, self.hash_blobs['adsp.mdt']))
        with self.assertRaisesRegex(ValueError, 'escapes'):
            builder.build_ace5_adsp_pack(self.adsp_dir)

        # 5. Overlapping PT_LOAD segments
        ov = copy.deepcopy(self.phdrs['adsp.mdt'])
        seg = list(ov[2])
        seg[3] = 0x9df00000  # overlaps segment 1
        ov[2] = tuple(seg)
        (self.adsp_dir / 'adsp.mdt').write_bytes(make_mdt(164, 0x9df00000, ov, self.hash_blobs['adsp.mdt']))
        with self.assertRaisesRegex(ValueError, 'Overlapping'):
            builder.build_ace5_adsp_pack(self.adsp_dir)

        # 6. Non-relocatable PT_LOAD (missing 0x08000000 bit)
        nr = copy.deepcopy(self.phdrs['adsp.mdt'])
        seg = list(nr[1])
        seg[6] = 0x5
        nr[1] = tuple(seg)
        (self.adsp_dir / 'adsp.mdt').write_bytes(make_mdt(164, 0x9df00000, nr, self.hash_blobs['adsp.mdt']))
        with self.assertRaisesRegex(ValueError, 'Non-relocatable'):
            builder.build_ace5_adsp_pack(self.adsp_dir)

        # 7. Wrong ELF machine on adsp.mdt
        (self.adsp_dir / 'adsp.mdt').write_bytes(make_mdt(1, 0x9df00000, self.phdrs['adsp.mdt'], self.hash_blobs['adsp.mdt']))
        with self.assertRaisesRegex(ValueError, 'encoding/type/machine'):
            builder.build_ace5_adsp_pack(self.adsp_dir)
        (self.adsp_dir / 'adsp.mdt').write_bytes(adsp_orig)

        # 8. Expected SHA-256 mismatch
        with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
            builder.build_ace5_adsp_pack(self.adsp_dir, expected_sha256='0' * 64)

    def test_symlink_rejected(self):
        with tempfile.TemporaryDirectory() as outside:
            ext = Path(outside) / 'adsp.b01'
            ext.write_bytes(self.payloads['adsp.b01'])
            link = self.adsp_dir / 'adsp.b01'
            link.unlink()
            try:
                link.symlink_to(ext)
            except OSError:
                self.skipTest('Creating symlinks requires platform permission')
            with self.assertRaisesRegex(ValueError, 'escapes directory or is a symlink'):
                builder.build_ace5_adsp_pack(self.adsp_dir)

    def test_cli_outputs_manifest_pin_and_overwrite_guard(self):
        out_dir = Path(self.temp.name) / 'out'
        pack_path = out_dir / 'ace5-adsp.gafw'
        man_path = out_dir / 'firmware.pack.json'
        pin_path = out_dir / 'giulia_audio_firmware_pin.h'

        rc = builder.main([
            '--adsp-dir', str(self.adsp_dir),
            '--out-pack', str(pack_path),
            '--out-manifest', str(man_path),
            '--pin-header', str(pin_path),
        ])
        self.assertEqual(rc, 0)
        self.assertTrue(pack_path.is_file() and man_path.is_file() and pin_path.is_file())
        manifest = json.loads(man_path.read_text(encoding='utf-8'))
        raw_pack = pack_path.read_bytes()
        self.assertEqual(manifest['package']['bytes'], len(raw_pack))
        self.assertEqual(manifest['package']['sha256'], hashlib.sha256(raw_pack).hexdigest())
        self.assertIn(f'GA_FIRMWARE_PACK_BYTES {len(raw_pack)}u', pin_path.read_text(encoding='utf-8'))
        # Check-only mode passes with exact expected SHA-256.
        self.assertEqual(
            builder.main(['--adsp-dir', str(self.adsp_dir), '--check-only',
                          '--expected-sha256', manifest['package']['sha256']]),
            0,
        )
        # Refuses to silently overwrite a different existing pack without --force.
        pack_path.write_bytes(b'DIFFERENT')
        with self.assertRaisesRegex(ValueError, 'Refusing to overwrite'):
            builder.main(['--adsp-dir', str(self.adsp_dir), '--out-pack', str(pack_path)])
        # --force succeeds cleanly.
        self.assertEqual(
            builder.main(['--adsp-dir', str(self.adsp_dir), '--out-pack', str(pack_path), '--force']),
            0,
        )
        self.assertEqual(pack_path.read_bytes(), raw_pack)

    def test_real_ace5_stock_adsp_directory_readonly(self):
        env_dir = os.environ.get('ACE5_ADSP_DIR')
        candidate = Path(env_dir) if env_dir else Path(r'E:\ace5-unixnu\stock\firmware\audio\adsp')
        if not candidate.is_dir():
            self.skipTest('Local Ace 5 stock ADSP directory not present on this host')

        expected_sha = '73363149ee1cac171565ed05ad1e7680fb72ddbfc85bd7a9e19189e71dca36d0'
        pack, manifest = builder.build_ace5_adsp_pack(candidate, expected_sha256=expected_sha)

        self.assertEqual(len(pack), 41590784)
        self.assertEqual(manifest['package']['bytes'], 41590784)
        self.assertEqual(manifest['package']['sha256'], expected_sha)
        self.assertEqual(manifest['package']['input_file_count'], 56)
        self.assertEqual(manifest['package']['segment_count'], 56)
        self.assertEqual(manifest['image_version'].get('QC_IMAGE_VERSION_STRING'),
                         'LPAIDSP.HT.1.0-00982.1-LANAI-1')
        self.assertEqual(len(manifest['split_mdt_duplicates']), 4)
        self.assertTrue(all(d['matches_mdt'] for d in manifest['split_mdt_duplicates']))
        self.assertEqual(
            [s['path'] for s in manifest['pd_sidecars']],
            ['adspr.jsn', 'adsps.jsn', 'adspua.jsn', 'battmgr.jsn'],
        )
        dtb_im, adsp_im = manifest['images']
        self.assertEqual((dtb_im['pas_id'], dtb_im['base'], dtb_im['capacity'], dtb_im['load_bytes']),
                         (36, 0x9de80000, 0x80000, 57344))
        self.assertEqual((adsp_im['pas_id'], adsp_im['base'], adsp_im['capacity'], adsp_im['load_bytes']),
                         (1, 0x9df00000, 0x5280000, 86507520))

        # Write firmware.pack.json into temp dir and verify valid UTF-8 pure-LF JSON.
        out_manifest = Path(self.temp.name) / 'firmware.pack.json'
        out_manifest.write_text(builder.render_manifest_json(manifest), encoding='utf-8', newline='\n')
        raw_json = out_manifest.read_bytes()
        self.assertNotIn(b'\r', raw_json)
        self.assertEqual(json.loads(raw_json.decode('utf-8'))['package']['sha256'], expected_sha)

        # Cross-validate real 41.59 MiB GAFWPK1 pack with C gab_validate() when compiler exists.
        if self.compiler:
            res = self.check_with_c_loader(pack)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn('56 segments, DTB span 57344, ADSP span 86507520', res.stdout)


if __name__ == '__main__':
    unittest.main()
