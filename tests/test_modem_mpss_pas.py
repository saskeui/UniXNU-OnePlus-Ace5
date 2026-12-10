"""Unit tests for SM8650 Ace 5 MPSS GMFWPK1 pack builder & C PAS 38+4 validator."""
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
SCRIPT = ROOT / 'scripts/build-ace5-mpss-pack.py'
SPEC = importlib.util.spec_from_file_location('build_ace5_mpss_pack', SCRIPT)
MOD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MOD)

REAL_MODEM_IMG = Path(r'E:\ace5-unixnu\stock\partitions\modem_a.img')


def _make_elf32_split(machine, entry, segs, hash_bytes=64):
    """Build synthetic Qualcomm split MDT + .b00 + .bNN + hash .bNN blobs."""
    phnum = len(segs) + 2
    hdr_bytes = 52 + 32 * phnum
    ident = b'\x7fELF\x01\x01\x01' + b'\x00' * 9
    ehdr = MOD.ELF32.pack(
        ident, 2, machine, 1, entry, 52, 0, 0, 52, 32, phnum, 0, 0, 0
    )
    phdrs = [MOD.PHDR32.pack(0, 0, 0, 0, hdr_bytes, 0, 0, 0)]
    seg_blobs = {}
    off = 0x1000
    for idx, (paddr, data, memsz, flags) in enumerate(segs, start=1):
        phdrs.append(MOD.PHDR32.pack(1, off, paddr, paddr, len(data), memsz,
                                     flags | MOD.QCOM_MDT_RELOCATABLE, 0x1000))
        if data:
            seg_blobs[idx] = data
        off += max(0x1000, ((len(data) + 0xfff) // 0x1000) * 0x1000)
    hash_idx = len(segs) + 1
    hash_blob = bytes((0x90 + (i & 0x3f)) for i in range(hash_bytes))
    phdrs.append(MOD.PHDR32.pack(0, hdr_bytes, 0, 0, hash_bytes, hash_bytes,
                                 MOD.QCOM_MDT_TYPE_HASH, 0))
    b00 = ehdr + b''.join(phdrs)
    mdt = b00 + hash_blob
    return mdt, b00, seg_blobs, hash_idx, hash_blob


def _synthetic_mpss_files():
    dtb_seg = b'\xd0\x0d\xfe\xed' + b'\x11' * 4092
    dtb_mdt, dtb_b00, dtb_segs, dtb_hi, dtb_hb = _make_elf32_split(
        1, 0x9B000000, [(0x9B000000, dtb_seg, 4096, 4)]
    )
    mp_s1 = (b'QC_IMAGE_VERSION_STRING=MPSS.TEST.5.0-UNIT\x00'
             + b'OEM_IMAGE_VERSION_STRING=TEST_OEM\x00'
             + b'\x22' * (8192 - 77))
    mp_mdt, mp_b00, mp_segs, mp_hi, mp_hb = _make_elf32_split(
        164, 0x8BC00000, [
            (0x8BC00000, mp_s1, 12288, 5),       # payload + 4096 BSS
            (0x8BC04000, b'', 4096, 6),          # pure BSS
            (0x8BC10000, b'\x33' * 4096, 4096, 4),
        ]
    )
    files = {
        'modem_dtb.mdt': dtb_mdt,
        'modem_dtb.b00': dtb_b00,
        f'modem_dtb.b{dtb_hi:02d}': dtb_hb,
        'modem.mdt': mp_mdt,
        'modem.b00': mp_b00,
        f'modem.b{mp_hi:02d}': mp_hb,
        'modemr.jsn': b'{"sr_version":{"major":1}}',
    }
    for idx, blob in dtb_segs.items():
        files[f'modem_dtb.b{idx:02d}'] = blob
    for idx, blob in mp_segs.items():
        files[f'modem.b{idx:02d}'] = blob
    return files


def _encode_83(name):
    if '.' in name:
        stem, ext = name.rsplit('.', 1)
    else:
        stem, ext = name, ''
    return stem.upper().ljust(8)[:8].encode('ascii') + ext.upper().ljust(3)[:3].encode('ascii')


def _lfn_entries(name, sfn_bytes):
    chk = 0
    for b in sfn_bytes:
        chk = (((chk & 1) << 7) + (chk >> 1) + b) & 0xFF
    utf16 = (name + '\x00').encode('utf-16le')
    pad_chars = (13 - ((len(utf16) // 2) % 13)) % 13
    utf16 += b'\xff\xff' * pad_chars
    chunks = [utf16[i:i + 26] for i in range(0, len(utf16), 26)]
    out = bytearray()
    for seq in range(len(chunks), 0, -1):
        ch = chunks[seq - 1]
        order = seq | (0x40 if seq == len(chunks) else 0)
        out.extend(struct.pack('<B10sBBB12sH4s', order, ch[0:10], 0x0F, 0, chk, ch[10:22], 0, ch[22:26]))
    return bytes(out)


def _build_fat16_image(files, bps=4096, spc=1):
    """Build a minimal valid FAT16 image with /image/<files>."""
    cluster_bytes = bps * spc
    resv = 1
    nfats = 2
    spf = 2
    rootent = 128
    root_sectors = (rootent * 32 + bps - 1) // bps
    fat = [0xFFF8, 0xFFFF]

    data_clusters = bytearray()
    next_cluster = 2

    def alloc_blob(blob):
        nonlocal next_cluster
        if not blob:
            return 0
        n = (len(blob) + cluster_bytes - 1) // cluster_bytes
        first = next_cluster
        for i in range(n):
            c = first + i
            while len(fat) <= c:
                fat.append(0)
            fat[c] = (c + 1) if i + 1 < n else 0xFFFF
            chunk = blob[i * cluster_bytes:(i + 1) * cluster_bytes]
            data_clusters.extend(chunk.ljust(cluster_bytes, b'\x00'))
        next_cluster += n
        return first

    # Allocate /image directory entries after allocating file data clusters
    img_dir = bytearray()
    for idx, (fname, blob) in enumerate(sorted(files.items()), start=1):
        c0 = alloc_blob(blob)
        if len(fname.split('.')[0]) > 8:
            short = f'FILE{idx:04d}'.encode('ascii') + fname.rsplit('.', 1)[1].upper().ljust(3)[:3].encode('ascii')
            img_dir.extend(_lfn_entries(fname, short))
        else:
            short = _encode_83(fname)
        img_dir.extend(struct.pack('<11sBBBHHHHHHHL', short, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, c0, len(blob)))
    img_dir_cluster = alloc_blob(bytes(img_dir))

    root = bytearray(root_sectors * bps)
    root[0:32] = struct.pack('<11sBBBHHHHHHHL', _encode_83('IMAGE'), 0x10, 0, 0, 0, 0, 0, 0, 0, 0, img_dir_cluster, 0)

    total_sectors = resv + nfats * spf + root_sectors + (len(data_clusters) // bps)
    bpb = bytearray(bps)
    bpb[0:3] = b'\xeb\x3c\x90'
    bpb[3:11] = b'TESTFAT '
    struct.pack_into('<HBHBHHBHHHII', bpb, 11, bps, spc, resv, nfats, rootent,
                     0, 0xF8, spf, 32, 64, 0, total_sectors)
    bpb[510:512] = b'\x55\xaa'

    fat_raw = bytearray(spf * bps)
    for i, val in enumerate(fat):
        struct.pack_into('<H', fat_raw, i * 2, val)

    return bytes(bpb) + bytes(fat_raw) * nfats + bytes(root) + bytes(data_clusters)


class ModemMpssPackTests(unittest.TestCase):
    def _write_dir(self, td, files):
        root = Path(td) / 'mpss'
        root.mkdir()
        for name, data in files.items():
            (root / name).write_bytes(data)
        return root

    def test_dir_and_fat16_deterministic_and_cli(self):
        files = _synthetic_mpss_files()
        with tempfile.TemporaryDirectory() as td:
            mpss_dir = self._write_dir(td, files)
            fat_path = Path(td) / 'modem_a.img'
            fat_path.write_bytes(_build_fat16_image(files))

            pack_dir, man_dir = MOD.build_ace5_mpss_pack(mpss_dir=mpss_dir)
            pack_img, man_img = MOD.build_ace5_mpss_pack(modem_img=fat_path)
            self.assertEqual(pack_dir, pack_img)
            self.assertEqual(man_dir['package']['sha256'], man_img['package']['sha256'])
            self.assertTrue(man_dir['lun5_read_only_enforced'])
            self.assertEqual(man_dir['package']['segment_count'], 4)
            self.assertEqual(man_dir['images'][0]['pas_id'], 38)
            self.assertEqual(man_dir['images'][1]['pas_id'], 4)
            self.assertEqual(man_dir['image_version']['QC_IMAGE_VERSION_STRING'], 'MPSS.TEST.5.0-UNIT')

            out_pack = Path(td) / 'mpss.gmfwpk1'
            out_man = Path(td) / 'firmware.pack.json'
            pin_h = Path(td) / 'giulia_modem_firmware_pin.h'
            rc = subprocess.run([
                sys.executable, str(SCRIPT),
                '--modem-img', str(fat_path),
                '--out-pack', str(out_pack),
                '--out-manifest', str(out_man),
                '--pin-header', str(pin_h),
                '--expected-sha256', man_dir['package']['sha256'],
            ], capture_output=True, text=True)
            self.assertEqual(rc.returncode, 0, rc.stderr)
            self.assertEqual(out_pack.read_bytes(), pack_dir)
            self.assertIn('GM_FIRMWARE_PACK_BYTES', pin_h.read_text(encoding='utf-8'))
            self.assertEqual(json.loads(out_man.read_text(encoding='utf-8'))['package']['sha256'],
                             man_dir['package']['sha256'])

            # Refuses overwriting a different file without --force, allows with --force
            out_pack.write_bytes(b'DIFFERENT_BYTES')
            rc2 = subprocess.run([
                sys.executable, str(SCRIPT), '--mpss-dir', str(mpss_dir),
                '--out-pack', str(out_pack),
            ], capture_output=True, text=True)
            self.assertNotEqual(rc2.returncode, 0)
            rc3 = subprocess.run([
                sys.executable, str(SCRIPT), '--mpss-dir', str(mpss_dir),
                '--out-pack', str(out_pack), '--force',
            ], capture_output=True, text=True)
            self.assertEqual(rc3.returncode, 0, rc3.stderr)
            self.assertEqual(out_pack.read_bytes(), pack_dir)

            # Wrong expected digest rejected
            rc4 = subprocess.run([
                sys.executable, str(SCRIPT), '--mpss-dir', str(mpss_dir),
                '--check-only', '--expected-sha256', '0' * 64,
            ], capture_output=True, text=True)
            self.assertNotEqual(rc4.returncode, 0)

    def test_negative_rejections(self):
        # 1. Out-of-carveout paddr
        files = _synthetic_mpss_files()
        bad_mdt, bad_b00, bad_segs, hi, hb = _make_elf32_split(
            164, 0x8BC00000, [(0x9B000000, b'\x11' * 4096, 4096, 4)]
        )
        files['modem.mdt'] = bad_mdt
        files['modem.b00'] = bad_b00
        files['modem.b01'] = bad_segs[1]
        files[f'modem.b{hi:02d}'] = hb
        with tempfile.TemporaryDirectory() as td:
            d = self._write_dir(td, files)
            with self.assertRaises(ValueError):
                MOD.build_ace5_mpss_pack(mpss_dir=d)

        # 2. Overlapping PT_LOAD segments
        files = _synthetic_mpss_files()
        ov_mdt, ov_b00, ov_segs, hi, hb = _make_elf32_split(
            164, 0x8BC00000, [
                (0x8BC00000, b'\x11' * 8192, 8192, 4),
                (0x8BC01000, b'\x22' * 4096, 4096, 4),
            ]
        )
        files['modem.mdt'] = ov_mdt
        files['modem.b00'] = ov_b00
        files['modem.b01'] = ov_segs[1]
        files['modem.b02'] = ov_segs[2]
        files[f'modem.b{hi:02d}'] = hb
        with tempfile.TemporaryDirectory() as td:
            d = self._write_dir(td, files)
            with self.assertRaises(ValueError):
                MOD.build_ace5_mpss_pack(mpss_dir=d)

        # 3. Wrong e_machine
        files = _synthetic_mpss_files()
        wm_mdt, wm_b00, wm_segs, hi, hb = _make_elf32_split(
            40, 0x8BC00000, [(0x8BC00000, b'\x11' * 4096, 4096, 4)]
        )
        files['modem.mdt'] = wm_mdt
        files['modem.b00'] = wm_b00
        files['modem.b01'] = wm_segs[1]
        files[f'modem.b{hi:02d}'] = hb
        with tempfile.TemporaryDirectory() as td:
            d = self._write_dir(td, files)
            with self.assertRaises(ValueError):
                MOD.build_ace5_mpss_pack(mpss_dir=d)

        # 4. Missing split segment
        files = _synthetic_mpss_files()
        del files['modem.b01']
        with tempfile.TemporaryDirectory() as td:
            d = self._write_dir(td, files)
            with self.assertRaises(ValueError):
                MOD.build_ace5_mpss_pack(mpss_dir=d)

        # 5. Corrupted .b00 duplicate mismatch
        files = _synthetic_mpss_files()
        files['modem.b00'] = b'\x00' + files['modem.b00'][1:]
        with tempfile.TemporaryDirectory() as td:
            d = self._write_dir(td, files)
            with self.assertRaises(ValueError):
                MOD.build_ace5_mpss_pack(mpss_dir=d)

    def test_c_validator_cross_check(self):
        clang = shutil.which('clang')
        if not clang:
            self.skipTest('clang not on PATH')
        files = _synthetic_mpss_files()
        with tempfile.TemporaryDirectory() as td:
            d = self._write_dir(td, files)
            pack_bytes, _ = MOD.build_ace5_mpss_pack(mpss_dir=d)
            pack_path = Path(td) / 'test.gmfwpk1'
            pack_path.write_bytes(pack_bytes)
            exe = Path(td) / ('mpss_pas_test.exe' if os.name == 'nt' else 'mpss_pas_test')
            comp = subprocess.run([
                clang, '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wshorten-64-to-32',
                '-I', str(ROOT / 'ios16/modem'),
                '-I', str(ROOT / 'ios16/platform'),
                str(ROOT / 'tests/ios16_modem_mpss_pas.c'),
                '-o', str(exe),
            ], capture_output=True, text=True)
            self.assertEqual(comp.returncode, 0, comp.stderr)
            run_unit = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run_unit.returncode, 0, run_unit.stderr)
            run_pack = subprocess.run([str(exe), str(pack_path)], capture_output=True, text=True)
            self.assertEqual(run_pack.returncode, 0, run_pack.stderr)
            self.assertIn('GMFWPK1 C-VALIDATED:', run_pack.stdout)

    def test_real_ace5_modem_a_img_if_present(self):
        if not REAL_MODEM_IMG.is_file():
            self.skipTest('Local stock modem_a.img not present on this host')
        pack, manifest = MOD.build_ace5_mpss_pack(modem_img=REAL_MODEM_IMG)
        self.assertEqual(len(pack), 153309184)
        self.assertEqual(hashlib.sha256(pack).hexdigest(),
                         '6e6c84c2f779a6eea79ab252184ce9c7e600a29275068d567604020e304affde')
        self.assertEqual(manifest['package']['segment_count'], 46)
        self.assertEqual(manifest['package']['input_file_count'], 44)
        self.assertTrue(manifest['lun5_read_only_enforced'])
        self.assertEqual(manifest['images'][0]['base_hex'], '0x9b000000')
        self.assertEqual(manifest['images'][1]['base_hex'], '0x8bc00000')


if __name__ == '__main__':
    unittest.main()
