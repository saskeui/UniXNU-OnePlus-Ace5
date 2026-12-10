"""Unit tests for WCN7850 GBFWPK1 pack builder and Mach-O __BT_FW embedder."""
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


def _load(name, rel):
    spec = importlib.util.spec_from_file_location(name, ROOT / rel)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BUILD = _load('build_ace5_bt_pack', 'scripts/build-ace5-bt-pack.py')
EMBED = _load('embed_bt_firmware', 'scripts/embed-bt-firmware.py')


def _sample_patch(size=600, dl_mode=3):
    buf = bytearray(b'\x5a' * size)
    struct.pack_into('<I', buf, 0, ((size - 4) << 8) | 1)
    struct.pack_into('<II', buf, 4, size - 36, size - 72)
    struct.pack_into('<BBBBHHHHI', buf, 12, 1, 0, dl_mode, 0, 0x0019, 0x0200, 0x694d, 0, 0)
    return bytes(buf)


def _sample_nvm(pad_len=64, wrapped=False):
    body = bytearray()
    # Tag 2: BD_ADDR
    body.extend(struct.pack('<HH8x', 2, 6) + bytes([0xad, 0x5a, 0, 0, 0, 0]))
    # Tag 17: HCI (IBS=0, baud=0x11 3.2 Mbps)
    body.extend(struct.pack('<HH8x', 17, 6) + bytes([0x15, 0x11, 0x22, 0x00, 0x2e, 0x00]))
    # Tag 27: Deep Sleep
    body.extend(struct.pack('<HH8x', 27, 4) + bytes([0x01, 0x01, 0x0a, 0x28]))
    if pad_len:
        body.extend(struct.pack('<HH8x', 99, pad_len) + bytes(range(pad_len)))
    inner = struct.pack('<I', (len(body) << 8) | 2) + bytes(body)
    if wrapped:
        return struct.pack('<I', (len(inner) << 8) | 4) + inner
    return inner


def _synthetic_arm64_kernel(*, include_marker=True, existing_seg=None, signed=False):
    cmds = bytearray()
    # __TEXT segment at VA 0xfffffe0007004000, fileoff 0x4000, size 0x4000
    cmds.extend(struct.pack(
        '<II16sQQQQiiII', 0x19, 72, b'__TEXT',
        0xfffffe0007004000, 0x4000, 0x4000, 0x4000, 5, 5, 0, 0,
    ))
    ncmds = 1
    if existing_seg:
        cmds.extend(struct.pack(
            '<II16sQQQQiiII', 0x19, 72, existing_seg,
            0xfffffe0007008000, 0x4000, 0x8000, 0x4000, 1, 1, 0, 0,
        ))
        ncmds += 1
    if signed:
        cmds.extend(struct.pack('<IIII', 0x1d, 16, 0x4000, 16))
        ncmds += 1

    img = bytearray(0xc000 if existing_seg else 0x8000)
    struct.pack_into('<8I', img, 0, 0xfeedfacf, 0x100000c, 0, 2, ncmds, len(cmds), 0, 0)
    img[32 : 32 + len(cmds)] = cmds
    if include_marker:
        marker = EMBED.KERNEL_MARKER + b'\x00'
        img[0x4000 : 0x4000 + len(marker)] = marker
    return bytes(img)


class Ace5BtPackTests(unittest.TestCase):
    def test_build_pack_and_embed_roundtrip(self):
        with tempfile.TemporaryDirectory() as td:
            bt_dir = Path(td) / 'bt'
            bt_dir.mkdir()
            (bt_dir / 'hmtbtfw20.tlv').write_bytes(_sample_patch(1000))
            (bt_dir / 'hmtnv20.bin').write_bytes(_sample_nvm(48))
            (bt_dir / 'hmtnv20.b0c').write_bytes(_sample_nvm(32, wrapped=True))
            (bt_dir / 'hmtbtfw20.ver').write_text('BTFW.HAMILTON.2.0.1-TEST\n', encoding='ascii')

            pack1, m1 = BUILD.build_pack_from_dir(bt_dir, extra_nvms=('hmtnv20.b0c',))
            pack2, m2 = BUILD.build_pack_from_dir(bt_dir, extra_nvms=('hmtnv20.b0c',))
            self.assertEqual(pack1, pack2)
            self.assertEqual(m1['pack_sha256'], m2['pack_sha256'])
            self.assertEqual(m1['asset_count'], 3)
            self.assertEqual(m1['version_string'], 'BTFW.HAMILTON.2.0.1-TEST')
            self.assertEqual(m1['assets'][0]['tlv']['edl_segments'], 5)
            self.assertEqual(m1['assets'][1]['tlv']['hci_baud_code'], '0x11')
            self.assertFalse(m1['assets'][1]['tlv']['hci_ibs_enabled'])
            self.assertTrue(m1['assets'][2]['tlv']['wrapped'])

            # Embed alongside an existing __GPU_FW segment without conflict.
            kernel = _synthetic_arm64_kernel(existing_seg=b'__GPU_FW')
            out, info = EMBED.append_pack(
                kernel, pack1, expected_sha256=bytes.fromhex(m1['pack_sha256']), required=True
            )
            self.assertEqual(info['segment'], '__BT_FW')
            self.assertEqual(info['bytes'], len(pack1))
            self.assertEqual(info['file_offset'] % 0x4000, 0)
            self.assertEqual(int(info['virtual_address'], 16) % 0x4000, 0)
            self.assertEqual(out[info['file_offset'] : info['file_offset'] + len(pack1)], pack1)

            # Duplicate __BT_FW embed must be rejected.
            with self.assertRaisesRegex(ValueError, 'already present'):
                EMBED.append_pack(out, pack1)

    def test_reject_malformed_tlv_nvm_and_tampered_pack(self):
        with self.assertRaises(ValueError):
            BUILD.validate_rampatch('hmtbtfw20.tlv', b'\x01' * 10)
        bad_nvm = struct.pack('<I', (16 << 8) | 2) + struct.pack('<HH8x', 17, 65535) + b'\x00' * 4
        with self.assertRaises(ValueError):
            BUILD.validate_nvm('hmtnv20.bin', bad_nvm)

        with tempfile.TemporaryDirectory() as td:
            bt_dir = Path(td) / 'bt'
            bt_dir.mkdir()
            (bt_dir / 'hmtbtfw20.tlv').write_bytes(_sample_patch(600))
            (bt_dir / 'hmtnv20.bin').write_bytes(_sample_nvm(16))
            pack, manifest = BUILD.build_pack_from_dir(bt_dir)

            # Corrupt 1 byte -> body SHA-256 must fail.
            corrupt = bytearray(pack)
            corrupt[4096] ^= 0xff
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                EMBED.validate_pack_container(bytes(corrupt))

            # Missing kernel marker -> rejected when required=True, allowed when required=False.
            no_marker = _synthetic_arm64_kernel(include_marker=False)
            with self.assertRaisesRegex(ValueError, 'firmware loader'):
                EMBED.append_pack(no_marker, pack, required=True)
            out_opt, _ = EMBED.append_pack(no_marker, pack, required=False)
            self.assertGreater(len(out_opt), len(no_marker))

            # Signed kernel must never be modified.
            signed = _synthetic_arm64_kernel(signed=True)
            with self.assertRaisesRegex(ValueError, 'Signed kernel'):
                EMBED.append_pack(signed, pack)

            # Explicit digest mismatch rejected.
            wrong = bytes([0] * 32)
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                EMBED.append_pack(_synthetic_arm64_kernel(), pack, expected_sha256=wrong)
            self.assertEqual(len(bytes.fromhex(manifest['pack_sha256'])), 32)


if __name__ == '__main__':
    unittest.main()
