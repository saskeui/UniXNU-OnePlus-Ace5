"""Pack a verified Android-v3/v4 UEFI image with a verified GIULIAESP FAT payload.

Optionally attaches an AVB v1.0 SHA256_RSA4096 hash footer (AVB0 + AVBf) sized
for a chained boot partition (e.g., 192 MiB boot_b on OnePlus Ace 5) and/or
converts the output into an Android Sparse v1.0 image.

Only writes a new host file. Does not flash or invoke adb/fastboot.
"""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

AVB_MAGIC = b'AVB0'
AVB_FOOTER_MAGIC = b'AVBf'
AVB_FOOTER_SIZE = 64
AVB_HEADER_SIZE = 256
AVB_ALGORITHM_TYPE_SHA256_RSA4096 = 2
AVB_DESCRIPTOR_TAG_PROPERTY = 0
AVB_DESCRIPTOR_TAG_HASH = 2
AVB_BLOCK_SIZE = 4096
AVB_RSA4096_BITS = 4096
AVB_RSA4096_BYTES = AVB_RSA4096_BITS // 8
AVB_RSA_EXPONENT = 65537
PKCS1_SHA256_DIGEST_INFO_PREFIX = bytes.fromhex('3031300d060960864801650304020105000420')

SPARSE_HEADER_MAGIC = 0xED26FF3A
SPARSE_MAJOR_VERSION = 1
SPARSE_MINOR_VERSION = 0
SPARSE_FILE_HDR_SZ = 28
SPARSE_CHUNK_HDR_SZ = 12
SPARSE_CHUNK_TYPE_RAW = 0xCAC1
SPARSE_CHUNK_TYPE_FILL = 0xCAC2
SPARSE_CHUNK_TYPE_DONT_CARE = 0xCAC3
SPARSE_MAX_RAW_BLOCKS = 8192  # 32 MiB per RAW chunk for fastboot compatibility


def require(value, message):
    if not value:
        raise SystemExit(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def _align_up(value, align):
    return ((value + align - 1) // align) * align


def _load_or_generate_rsa4096(key_path=None):
    """Return (n, d, e) for an RSA-4096 key using cryptography or openssl CLI."""
    try:
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import rsa

        if key_path is not None:
            priv = serialization.load_pem_private_key(Path(key_path).read_bytes(), password=None)
        else:
            priv = rsa.generate_private_key(public_exponent=AVB_RSA_EXPONENT, key_size=AVB_RSA4096_BITS)
        nums = priv.private_numbers()
        pub_nums = nums.public_numbers
        require(pub_nums.e == AVB_RSA_EXPONENT, f'AVB RSA key must use e={AVB_RSA_EXPONENT}')
        require(pub_nums.n.bit_length() == AVB_RSA4096_BITS, f'AVB RSA key must be {AVB_RSA4096_BITS}-bit')
        return pub_nums.n, nums.d, pub_nums.e
    except ImportError:
        pass

    openssl = shutil.which('openssl')
    require(openssl is not None, 'AVB RSA-4096 signing requires python cryptography or openssl CLI')
    with tempfile.TemporaryDirectory() as td:
        pem = Path(key_path) if key_path is not None else Path(td) / 'ephemeral_rsa4096.pem'
        if key_path is None:
            subprocess.run([openssl, 'genrsa', '-out', str(pem), str(AVB_RSA4096_BITS)],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        text = subprocess.check_output(
            [openssl, 'rsa', '-in', str(pem), '-text', '-noout'],
            text=True, stderr=subprocess.DEVNULL,
        )

    def _parse_hex_section(label):
        lines = text.splitlines()
        hex_chunks = []
        capture = False
        for line in lines:
            if not capture:
                if line.strip().startswith(label):
                    capture = True
                continue
            if line.startswith('    ') or line.startswith('\t'):
                hex_chunks.append(line.strip().replace(':', ''))
            else:
                break
        require(hex_chunks, f'Failed to parse {label} from openssl rsa output')
        return int(''.join(hex_chunks), 16)

    n = _parse_hex_section('modulus:')
    d = _parse_hex_section('privateExponent:')
    require(n.bit_length() == AVB_RSA4096_BITS, f'AVB RSA key must be {AVB_RSA4096_BITS}-bit')
    return n, d, AVB_RSA_EXPONENT


def _encode_avb_rsa_public_key(n):
    """Encode 1032-byte AvbRSAPublicKeyHeader + n + rr (big-endian)."""
    b = 1 << 32
    n0inv = (b - pow(n % b, -1, b)) % b
    r = 1 << AVB_RSA4096_BITS
    rr = (r * r) % n
    return (
        struct.pack('>II', AVB_RSA4096_BITS, n0inv)
        + n.to_bytes(AVB_RSA4096_BYTES, 'big')
        + rr.to_bytes(AVB_RSA4096_BYTES, 'big')
    )


def _rsa4096_pkcs1v15_sign_sha256(digest, n, d):
    """Deterministic RSASSA-PKCS1-v1_5 SHA-256 signature (512 bytes)."""
    require(len(digest) == 32, 'Expected 32-byte SHA-256 digest')
    digest_info = PKCS1_SHA256_DIGEST_INFO_PREFIX + digest
    ps_len = AVB_RSA4096_BYTES - 3 - len(digest_info)
    require(ps_len >= 8, 'Invalid PKCS#1 padding length')
    em = b'\x00\x01' + (b'\xff' * ps_len) + b'\x00' + digest_info
    sig_int = pow(int.from_bytes(em, 'big'), d, n)
    return sig_int.to_bytes(AVB_RSA4096_BYTES, 'big')


def _build_avb_hash_descriptor(image_size, partition_name, salt, digest):
    pn_bytes = partition_name.encode('utf-8')
    algo_bytes = b'sha256'.ljust(32, b'\x00')
    body = (
        struct.pack(
            '>Q32sIIII60s',
            image_size,
            algo_bytes,
            len(pn_bytes),
            len(salt),
            len(digest),
            0,
            b'\x00' * 60,
        )
        + pn_bytes
        + salt
        + digest
    )
    pad = (-len(body)) % 8
    body += b'\x00' * pad
    return struct.pack('>QQ', AVB_DESCRIPTOR_TAG_HASH, len(body)) + body


def _build_avb_property_descriptor(key, value):
    k_bytes = key.encode('utf-8')
    v_bytes = value.encode('utf-8')
    body = struct.pack('>QQ', len(k_bytes), len(v_bytes)) + k_bytes + b'\x00' + v_bytes + b'\x00'
    pad = (-len(body)) % 8
    body += b'\x00' * pad
    return struct.pack('>QQ', AVB_DESCRIPTOR_TAG_PROPERTY, len(body)) + body


def build_avb_hash_footer_artifacts(
    raw_image,
    partition_bytes,
    partition_name='boot',
    key_path=None,
    salt=None,
    os_version='14',
    security_patch='2025-12-01',
    rollback_index=0,
    release_string='avbtool 1.2.0',
):
    """Build AVB0 vbmeta block + 64-byte AVBf footer for a raw boot image.

    Returns a dict with vbmeta_offset, vbmeta_blob, footer_blob, and metadata.
    Does not materialize the zero gap in RAM so callers can stream either raw
    or sparse output efficiently.
    """
    require(partition_bytes >= 4 * AVB_BLOCK_SIZE, 'AVB partition size too small')
    require(partition_bytes % AVB_BLOCK_SIZE == 0, 'AVB partition size must be 4096-byte aligned')
    require(bool(partition_name) and len(partition_name) < 64, 'Invalid AVB partition name')

    orig_size = len(raw_image)
    vbmeta_offset = _align_up(orig_size, AVB_BLOCK_SIZE)
    if salt is None:
        salt = hashlib.sha256(b'giulia-avb-salt:' + raw_image).digest()[:16]
    else:
        salt = bytes(salt)
    image_digest = hashlib.sha256(salt + raw_image).digest()

    descriptors = bytearray()
    descriptors += _build_avb_hash_descriptor(orig_size, partition_name, salt, image_digest)
    if os_version:
        descriptors += _build_avb_property_descriptor(
            f'com.android.build.{partition_name}.os_version', os_version
        )
    if security_patch:
        descriptors += _build_avb_property_descriptor(
            f'com.android.build.{partition_name}.security_patch', security_patch
        )

    n, d, _ = _load_or_generate_rsa4096(key_path=key_path)
    pubkey_blob = _encode_avb_rsa_public_key(n)
    require(len(pubkey_blob) == 8 + 2 * AVB_RSA4096_BYTES, 'Unexpected AVB pubkey blob size')

    descriptors_offset = 0
    descriptors_size = len(descriptors)
    public_key_offset = descriptors_size
    public_key_size = len(pubkey_blob)
    public_key_metadata_offset = public_key_offset + public_key_size
    public_key_metadata_size = 0

    aux_raw = bytes(descriptors) + pubkey_blob
    aux_block = aux_raw + b'\x00' * ((-len(aux_raw)) % 64)

    hash_offset = 0
    hash_size = 32
    signature_offset = 32
    signature_size = AVB_RSA4096_BYTES
    auth_block_size = _align_up(hash_size + signature_size, 64)  # 576

    rel_bytes = release_string.encode('ascii')[:47].ljust(48, b'\x00')
    header = struct.pack(
        '>4sIIQQIQQQQQQQQQQQII48s80s',
        AVB_MAGIC,
        1,  # required_libavb_version_major
        0,  # required_libavb_version_minor
        auth_block_size,
        len(aux_block),
        AVB_ALGORITHM_TYPE_SHA256_RSA4096,
        hash_offset,
        hash_size,
        signature_offset,
        signature_size,
        public_key_offset,
        public_key_size,
        public_key_metadata_offset,
        public_key_metadata_size,
        descriptors_offset,
        descriptors_size,
        rollback_index,
        0,  # flags
        0,  # rollback_index_location
        rel_bytes,
        b'\x00' * 80,
    )
    require(len(header) == AVB_HEADER_SIZE, 'Internal error: AVB header size != 256')

    hdr_aux_hash = hashlib.sha256(header + aux_block).digest()
    signature = _rsa4096_pkcs1v15_sign_sha256(hdr_aux_hash, n, d)
    # Self-verify RSA-4096 PKCS#1 v1.5 signature before emitting artifacts
    check_em = pow(int.from_bytes(signature, 'big'), AVB_RSA_EXPONENT, n).to_bytes(AVB_RSA4096_BYTES, 'big')
    digest_info = PKCS1_SHA256_DIGEST_INFO_PREFIX + hdr_aux_hash
    expected_em = b'\x00\x01' + b'\xff' * (AVB_RSA4096_BYTES - 3 - len(digest_info)) + b'\x00' + digest_info
    require(check_em == expected_em, 'Internal error: AVB RSA-4096 self-verification failed')
    auth_block = (hdr_aux_hash + signature).ljust(auth_block_size, b'\x00')

    vbmeta_blob = header + auth_block + aux_block
    vbmeta_size = len(vbmeta_blob)
    vbmeta_end_aligned = vbmeta_offset + _align_up(vbmeta_size, AVB_BLOCK_SIZE)
    require(
        vbmeta_end_aligned <= partition_bytes - AVB_BLOCK_SIZE,
        f'Boot image ({orig_size} B) + AVB metadata ({vbmeta_size} B) exceeds partition ({partition_bytes} B)',
    )

    footer_blob = struct.pack(
        '>4sIIQQQ28s',
        AVB_FOOTER_MAGIC,
        1,  # version_major
        0,  # version_minor
        orig_size,
        vbmeta_offset,
        vbmeta_size,
        b'\x00' * 28,
    )
    require(len(footer_blob) == AVB_FOOTER_SIZE, 'Internal error: AVB footer size != 64')

    return {
        'partition_name': partition_name,
        'partition_bytes': partition_bytes,
        'original_image_size': orig_size,
        'vbmeta_offset': vbmeta_offset,
        'vbmeta_size': vbmeta_size,
        'vbmeta_blob': vbmeta_blob,
        'footer_blob': footer_blob,
        'algorithm': 'SHA256_RSA4096',
        'hash_algorithm': 'sha256',
        'salt': salt.hex(),
        'digest': image_digest.hex(),
        'public_key_sha256': hashlib.sha256(pubkey_blob).hexdigest(),
        'os_version': os_version,
        'security_patch': security_patch,
    }


def append_avb_hash_footer(raw_image, partition_bytes, partition_name='boot', **kwargs):
    """Build a complete raw partition-sized image with AVB0 header and AVBf footer."""
    art = build_avb_hash_footer_artifacts(
        raw_image, partition_bytes, partition_name=partition_name, **kwargs
    )
    out = bytearray(partition_bytes)
    out[0:len(raw_image)] = raw_image
    vb_off = art['vbmeta_offset']
    vb_blob = art['vbmeta_blob']
    out[vb_off:vb_off + len(vb_blob)] = vb_blob
    out[partition_bytes - AVB_FOOTER_SIZE:partition_bytes] = art['footer_blob']
    return bytes(out), art


def verify_avb_hash_footer(image_bytes, expected_partition_name=None):
    """Strict libavb-compatible verifier for an AVB v1.0 SHA256_RSA4096 hash footer."""
    total_size = len(image_bytes)
    if total_size < 2 * AVB_BLOCK_SIZE or total_size % AVB_BLOCK_SIZE != 0:
        raise ValueError(f'Invalid AVB partition image size: {total_size}')
    footer = image_bytes[total_size - AVB_FOOTER_SIZE:total_size]
    magic, ver_maj, ver_min, orig_size, vb_off, vb_sz = struct.unpack('>4sIIQQQ', footer[:36])
    if magic != AVB_FOOTER_MAGIC:
        raise ValueError(f'Invalid AVB footer magic: {magic!r}')
    if (ver_maj, ver_min) != (1, 0):
        raise ValueError(f'Unsupported AVB footer version: {ver_maj}.{ver_min}')
    if footer[36:] != b'\x00' * 28:
        raise ValueError('Non-zero AVB footer reserved bytes')
    if orig_size == 0 or orig_size > vb_off:
        raise ValueError(f'Invalid AVB original_image_size={orig_size} vs vbmeta_offset={vb_off}')
    if vb_off % AVB_BLOCK_SIZE != 0 or vb_sz < AVB_HEADER_SIZE or vb_sz % 64 != 0:
        raise ValueError(f'Unaligned AVB vbmeta_offset=0x{vb_off:x} or vbmeta_size={vb_sz}')
    if vb_off + vb_sz > total_size - AVB_FOOTER_SIZE:
        raise ValueError('AVB vbmeta overlaps footer or exceeds partition size')

    vb = image_bytes[vb_off:vb_off + vb_sz]
    hdr = vb[:AVB_HEADER_SIZE]
    (
        vb_magic, req_maj, req_min, auth_sz, aux_sz, algo,
        hash_off, hash_sz, sig_off, sig_sz,
        pk_off, pk_sz, pkm_off, pkm_sz,
        desc_off, desc_sz, rollback, flags, rollback_loc,
    ) = struct.unpack('>4sIIQQIQQQQQQQQQQQII', hdr[:128])
    if vb_magic != AVB_MAGIC:
        raise ValueError(f'Invalid AVB header magic: {vb_magic!r}')
    if req_maj != 1:
        raise ValueError(f'Unsupported AVB header major version: {req_maj}')
    if auth_sz % 64 != 0 or aux_sz % 64 != 0 or AVB_HEADER_SIZE + auth_sz + aux_sz != vb_sz:
        raise ValueError('Invalid AVB auth/aux block sizing')
    if algo != AVB_ALGORITHM_TYPE_SHA256_RSA4096:
        raise ValueError(f'Expected SHA256_RSA4096 (2), got algorithm={algo}')
    if hash_sz != 32 or sig_sz != AVB_RSA4096_BYTES or hash_off + hash_sz > auth_sz or sig_off + sig_sz > auth_sz:
        raise ValueError('Invalid AVB hash/signature bounds')
    if pk_sz != 8 + 2 * AVB_RSA4096_BYTES or pk_off + pk_sz > aux_sz:
        raise ValueError('Invalid AVB RSA-4096 public key bounds')
    if desc_off + desc_sz > aux_sz or pkm_off + pkm_sz > aux_sz:
        raise ValueError('Invalid AVB descriptor/metadata bounds')

    auth = vb[AVB_HEADER_SIZE:AVB_HEADER_SIZE + auth_sz]
    aux = vb[AVB_HEADER_SIZE + auth_sz:AVB_HEADER_SIZE + auth_sz + aux_sz]

    calc_hdr_hash = hashlib.sha256(hdr + aux).digest()
    stored_hdr_hash = auth[hash_off:hash_off + hash_sz]
    if calc_hdr_hash != stored_hdr_hash:
        raise ValueError('AVB header+aux SHA-256 mismatch')

    pk = aux[pk_off:pk_off + pk_sz]
    key_bits, n0inv = struct.unpack('>II', pk[:8])
    if key_bits != AVB_RSA4096_BITS:
        raise ValueError(f'Unexpected AVB RSA key bits: {key_bits}')
    n = int.from_bytes(pk[8:8 + AVB_RSA4096_BYTES], 'big')
    rr = int.from_bytes(pk[8 + AVB_RSA4096_BYTES:8 + 2 * AVB_RSA4096_BYTES], 'big')
    b = 1 << 32
    expected_n0inv = (b - pow(n % b, -1, b)) % b
    expected_rr = ((1 << key_bits) * (1 << key_bits)) % n
    if n0inv != expected_n0inv or rr != expected_rr:
        raise ValueError('AVB RSA public key Montgomery constants (n0inv/rr) invalid')

    sig = auth[sig_off:sig_off + sig_sz]
    em = pow(int.from_bytes(sig, 'big'), AVB_RSA_EXPONENT, n).to_bytes(AVB_RSA4096_BYTES, 'big')
    digest_info = PKCS1_SHA256_DIGEST_INFO_PREFIX + calc_hdr_hash
    expected_em = b'\x00\x01' + b'\xff' * (AVB_RSA4096_BYTES - 3 - len(digest_info)) + b'\x00' + digest_info
    if em != expected_em:
        raise ValueError('AVB RSA-4096 PKCS#1 v1.5 signature verification failed')

    # Parse and verify descriptors
    d = aux[desc_off:desc_off + desc_sz]
    off = 0
    hash_descs = []
    props = {}
    while off < len(d):
        if off + 16 > len(d):
            raise ValueError('Truncated AVB descriptor header')
        tag, num_bytes = struct.unpack('>QQ', d[off:off + 16])
        if num_bytes % 8 != 0 or off + 16 + num_bytes > len(d):
            raise ValueError('Invalid AVB descriptor length/alignment')
        body = d[off + 16:off + 16 + num_bytes]
        if tag == AVB_DESCRIPTOR_TAG_HASH:
            img_sz, h_algo, pn_len, salt_len, dig_len, h_flags = struct.unpack('>Q32sIIII', body[:56])
            pn = body[116:116 + pn_len].decode('utf-8')
            salt = body[116 + pn_len:116 + pn_len + salt_len]
            dig = body[116 + pn_len + salt_len:116 + pn_len + salt_len + dig_len]
            if h_algo.rstrip(b'\x00') != b'sha256':
                raise ValueError(f'Unexpected hash descriptor algorithm: {h_algo!r}')
            if img_sz != orig_size:
                raise ValueError(f'Hash descriptor image_size {img_sz} != footer orig_size {orig_size}')
            actual_dig = hashlib.sha256(salt + image_bytes[:img_sz]).digest()
            if actual_dig != dig:
                raise ValueError('AVB HashDescriptor payload SHA-256 mismatch')
            hash_descs.append({'partition_name': pn, 'image_size': img_sz, 'salt': salt.hex(), 'digest': dig.hex(), 'flags': h_flags})
        elif tag == AVB_DESCRIPTOR_TAG_PROPERTY:
            kl, vl = struct.unpack('>QQ', body[:16])
            k = body[16:16 + kl].decode('utf-8')
            v = body[16 + kl + 1:16 + kl + 1 + vl].decode('utf-8')
            props[k] = v
        off += 16 + num_bytes

    if len(hash_descs) != 1:
        raise ValueError(f'Expected 1 AVB HashDescriptor, found {len(hash_descs)}')
    if expected_partition_name is not None and hash_descs[0]['partition_name'] != expected_partition_name:
        raise ValueError(
            f"Partition name mismatch: {hash_descs[0]['partition_name']!r} != {expected_partition_name!r}"
        )

    return {
        'partition_bytes': total_size,
        'original_image_size': orig_size,
        'vbmeta_offset': vb_off,
        'vbmeta_size': vb_sz,
        'algorithm': 'SHA256_RSA4096',
        'rollback_index': rollback,
        'flags': flags,
        'rollback_index_location': rollback_loc,
        'hash_descriptor': hash_descs[0],
        'properties': props,
        'public_key_sha256': hashlib.sha256(pk).hexdigest(),
    }


def _iter_block_chunks(data, block_size=AVB_BLOCK_SIZE):
    """Yield ('RAW', bytes) or ('ZERO', num_blocks) chunks for a 4K-aligned buffer."""
    require(len(data) % block_size == 0, 'Sparse input must be block-size aligned')
    zero_block = b'\x00' * block_size
    n_blocks = len(data) // block_size
    mv = memoryview(data)
    i = 0
    while i < n_blocks:
        if mv[i * block_size:(i + 1) * block_size] == zero_block:
            j = i + 1
            while j < n_blocks and mv[j * block_size:(j + 1) * block_size] == zero_block:
                j += 1
            yield ('ZERO', j - i)
            i = j
        else:
            j = i + 1
            while (
                j < n_blocks
                and (j - i) < SPARSE_MAX_RAW_BLOCKS
                and mv[j * block_size:(j + 1) * block_size] != zero_block
            ):
                j += 1
            yield ('RAW', bytes(mv[i * block_size:j * block_size]))
            i = j


def write_android_sparse(output_file, segments, total_bytes, block_size=AVB_BLOCK_SIZE):
    """Write an Android Sparse v1.0 image from ordered ('RAW', bytes) / ('ZERO', nblocks) segments.

    Uses CHUNK_TYPE_FILL(0x00000000) for zero runs so flashing actively clears
    stale bytes in the target partition while keeping sparse size minimal.
    """
    require(total_bytes % block_size == 0, 'Sparse total_bytes must be block-size aligned')
    total_blocks = total_bytes // block_size

    chunks = []
    block_sum = 0
    for kind, val in segments:
        if kind == 'ZERO':
            if val <= 0:
                continue
            if chunks and chunks[-1][0] == 'ZERO':
                chunks[-1] = ('ZERO', chunks[-1][1] + val)
            else:
                chunks.append(('ZERO', val))
            block_sum += val
        elif kind == 'RAW':
            if not val:
                continue
            for sub_kind, sub_val in _iter_block_chunks(val, block_size=block_size):
                if sub_kind == 'ZERO':
                    if chunks and chunks[-1][0] == 'ZERO':
                        chunks[-1] = ('ZERO', chunks[-1][1] + sub_val)
                    else:
                        chunks.append(('ZERO', sub_val))
                    block_sum += sub_val
                else:
                    n_blks = len(sub_val) // block_size
                    chunks.append(('RAW', sub_val))
                    block_sum += n_blks
        else:
            raise ValueError(f'Unknown sparse segment kind: {kind}')

    require(block_sum == total_blocks, f'Sparse block sum {block_sum} != total_blocks {total_blocks}')

    file_hdr = struct.pack(
        '<IHHHHIIII',
        SPARSE_HEADER_MAGIC,
        SPARSE_MAJOR_VERSION,
        SPARSE_MINOR_VERSION,
        SPARSE_FILE_HDR_SZ,
        SPARSE_CHUNK_HDR_SZ,
        block_size,
        total_blocks,
        len(chunks),
        0,  # image_checksum
    )
    output_file.write(file_hdr)
    for kind, val in chunks:
        if kind == 'ZERO':
            chunk_hdr = struct.pack('<HHII', SPARSE_CHUNK_TYPE_FILL, 0, val, SPARSE_CHUNK_HDR_SZ + 4)
            output_file.write(chunk_hdr)
            output_file.write(b'\x00\x00\x00\x00')
        else:
            n_blks = len(val) // block_size
            chunk_hdr = struct.pack('<HHII', SPARSE_CHUNK_TYPE_RAW, 0, n_blks, SPARSE_CHUNK_HDR_SZ + len(val))
            output_file.write(chunk_hdr)
            output_file.write(val)
    return {'block_size': block_size, 'total_blocks': total_blocks, 'total_chunks': len(chunks)}


def _stream_avb_raw_image(output_file, raw_boot, avb_art):
    """Stream partition-sized raw boot image + AVB0 + zero gap + AVBf and return sha256."""
    h = hashlib.sha256()
    vb_off = avb_art['vbmeta_offset']
    vb_blob = avb_art['vbmeta_blob']
    part_bytes = avb_art['partition_bytes']
    footer = avb_art['footer_blob']

    def _emit(buf):
        output_file.write(buf)
        h.update(buf)

    _emit(raw_boot)
    pad1 = vb_off - len(raw_boot)
    if pad1:
        _emit(b'\x00' * pad1)
    _emit(vb_blob)
    gap = (part_bytes - AVB_FOOTER_SIZE) - (vb_off + len(vb_blob))
    zero_mb = b'\x00' * (1024 * 1024)
    while gap > 0:
        n = min(gap, len(zero_mb))
        _emit(zero_mb[:n])
        gap -= n
    _emit(footer)
    return h.hexdigest()


def _compute_avb_raw_sha256(raw_boot, avb_art):
    """Compute exact SHA-256 of the full partition-sized AVB image without allocating gap RAM."""
    h = hashlib.sha256()
    vb_off = avb_art['vbmeta_offset']
    vb_blob = avb_art['vbmeta_blob']
    part_bytes = avb_art['partition_bytes']
    h.update(raw_boot)
    if vb_off > len(raw_boot):
        h.update(b'\x00' * (vb_off - len(raw_boot)))
    h.update(vb_blob)
    gap = (part_bytes - AVB_FOOTER_SIZE) - (vb_off + len(vb_blob))
    zero_mb = b'\x00' * (1024 * 1024)
    while gap > 0:
        n = min(gap, len(zero_mb))
        h.update(zero_mb[:n])
        gap -= n
    h.update(avb_art['footer_blob'])
    return h.hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--firmware', type=Path, required=True)
    p.add_argument('--firmware-report', type=Path, required=True)
    p.add_argument('--payload', type=Path, required=True)
    p.add_argument('--payload-report', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--header-version', type=int, choices=[3, 4], default=4,
                   help='3 selects boot_b v3 (bypasses init_boot_b on OnePlus Ace 5 ABL)')
    p.add_argument('--avb-partition-bytes', type=int, default=0,
                   help='If > 0 (e.g. 201326592 for 192 MiB boot_b), pad to this size and append AVB v1.0 SHA256_RSA4096 hash footer (AVB0 + AVBf)')
    p.add_argument('--avb-partition-name', type=str, default='boot',
                   help='AVB HashDescriptor partition name (default: boot)')
    p.add_argument('--avb-key', type=Path, default=None,
                   help='Optional RSA-4096 PEM private key for AVB signing (ephemeral key generated if omitted)')
    p.add_argument('--avb-os-version', type=str, default='14',
                   help='Optional AVB com.android.build.<part>.os_version property (default: 14)')
    p.add_argument('--avb-security-patch', type=str, default='2025-12-01',
                   help='Optional AVB com.android.build.<part>.security_patch property (default: 2025-12-01)')
    p.add_argument('--sparse', action='store_true',
                   help='Write output as an Android Sparse v1.0 4K-block image (recommended with --avb-partition-bytes)')
    args = p.parse_args()
    require(args.output.resolve() not in (args.firmware.resolve(), args.payload.resolve()), 'Output must be a new path')
    firmware = args.firmware.read_bytes()
    fw_report = json.loads(args.firmware_report.read_text())
    require(sha(firmware) == fw_report['sha256'], 'Firmware SHA256 mismatch')
    require(fw_report['status'] == 'offline-image-checks-passed', 'Firmware was not verified')
    require(len(firmware) >= 4096 and firmware[:8] == b'ANDROID!', 'Not an Android boot image')
    require(struct.unpack_from('<I', firmware, 40)[0] == 4, 'Requires header v4')
    signature_size = struct.unpack_from('<I', firmware, 1580)[0]
    require(signature_size in (0, 4096), 'Unexpected boot signature size')
    if signature_size:
        require(firmware[-signature_size:] == bytes(signature_size),
                'Refusing to modify a signed boot image')
    kernel_size = struct.unpack_from('<I', firmware, 8)[0]
    require(0 < kernel_size <= len(firmware) - 4096, 'Invalid kernel size')
    payload = args.payload.read_bytes()
    pr = json.loads(args.payload_report.read_text())
    if pr.get('hall_prepare_handoff'):
        require(pr.get('physical_slider_worker') is True and
                fw_report.get('hall_prepare_handoff_available') is True,
                'Slider requires matched native Hall preparation and bounded loader handoff')
    if pr.get('modem_contract'):
        mc = pr['modem_contract']
        from ios16_modem import build_binding
        require(mc.get('build_binding') == build_binding(), 'Modem firmware/resource/Apple evidence binding mismatch')
        require(mc.get('schema') == 1 and mc.get('runtime_abi') == 1 and
                mc.get('board') == 'giulia' and mc.get('system_build') == '20H392' and
                mc.get('platform_broker_included') is True,
                'Modem payload contract mismatch')
        require(mc.get('mode') in ('disabled', 'diagnostic') and
                mc.get('native_provider_included') is False and
                mc.get('cellular_policy') == 'disabled' and not mc.get('baseband_paths'),
                'Native modem firmware handoff is not qualified by this UEFI packer')
    if pr.get('gpu_gunyah_handoff'):
        require(pr.get('gpu_mode') in (1, 2, 3) and fw_report.get('gpu_gunyah_handoff_available') is True,
                'GPU Gunyah resources require the matching UEFI capture and loader handoff')
    if pr.get('gpu_power_handoff'):
        require(pr.get('gpu_mode') == 3 and fw_report.get('gpu_power_handoff_available') is True,
                'GPU mode 3 requires the matched GPU prepare protocol and fixed ADT loader')
    if pr.get('wifi_pcie_handoff'):
        if pr.get('wifi_stock_handoff'):
            require(fw_report.get('wifi_stock_handoff_available') is True,
                    'Payload requires the PKG110 stock PCIe initialization profile')
        if pr.get('wifi_cesta_handoff'):
            require(fw_report.get('wifi_cesta_handoff_available') is True,
                    'Payload requires the CESTA/CRM PCIe resource handoff')
        require(fw_report.get('wifi_pcie_handoff_available') is True,
                'PCIe payload requires the matching native Wi-Fi firmware adapter and loader')
        require(pr.get('wifi_pcie_report_version', 1) == fw_report.get('wifi_pcie_report_version', 1),
                'PCIe firmware/loader report ABI does not match the payload profile')
    require(len(payload) == pr['payload_bytes'] and sha(payload) == pr['payload_sha256'], 'Payload SHA256/size mismatch')
    require(512 <= len(payload) <= 224 * 1024 * 1024, 'Payload exceeds first-entry memory budget')
    require(payload[510:512] == b'\x55\xaa' and payload[82:90] == b'FAT32   ', 'Not a FAT32 payload')
    require(payload[71:82] == b'GIULIAESP  ', 'Unexpected FAT label')
    require(struct.unpack_from('<H', payload, 11)[0] == 512, 'Unexpected FAT sector size')
    require(struct.unpack_from('<I', payload, 32)[0] * 512 == len(payload), 'FAT size mismatch')
    header = bytearray(firmware[:4096])
    if args.header_version == 3:
        # Boot v3 carries its generic ramdisk in boot.img. Some v4 loaders
        # prefer a separate init_boot partition even for a downloaded image.
        struct.pack_into('<I', header, 20, 1580)
        struct.pack_into('<I', header, 40, 3)
        struct.pack_into('<I', header, 1580, 0)
        signature_size = 0
    struct.pack_into('<I', header, 12, len(payload))
    old_kernel = firmware[4096:4096 + kernel_size]
    decoder = zlib.decompressobj(16 + zlib.MAX_WBITS)
    raw = decoder.decompress(old_kernel) + decoder.flush()
    require(decoder.eof and decoder.unused_data[:4] == b'\xd0\x0d\xfe\xed', 'Missing gzip/FDT kernel layout')
    # The firmware receives a DT whose Android initrd range can be stale.
    # Pin the exact payload size/CRC for a bounded, read-only reserved-RAM scan.
    crc = zlib.crc32(payload)
    with tempfile.TemporaryDirectory() as directory:
        dtb = Path(directory) / 'giulia.dtb'
        dtb.write_bytes(decoder.unused_data)
        for name, value in [('unixnu,payload-bytes', len(payload)), ('unixnu,payload-crc32', crc)]:
            subprocess.run(['fdtput', '-t', 'x', str(dtb), '/chosen', name, f'{value:x}'], check=True)
        kernel = gzip.compress(raw, mtime=0) + dtb.read_bytes()
    struct.pack_into('<I', header, 8, len(kernel))
    raw_boot = (
        bytes(header)
        + kernel
        + bytes(-len(kernel) % 4096)
        + payload
        + bytes(-len(payload) % 4096)
        + bytes(signature_size)
    )
    raw_boot_sha = sha(raw_boot)

    avb_art = None
    if args.avb_partition_bytes:
        avb_art = build_avb_hash_footer_artifacts(
            raw_boot,
            args.avb_partition_bytes,
            partition_name=args.avb_partition_name,
            key_path=args.avb_key,
            os_version=args.avb_os_version,
            security_patch=args.avb_security_patch,
        )

    args.output.parent.mkdir(parents=True, exist_ok=True)
    sparse_info = None
    raw_partition_sha = None
    with args.output.open('xb') as f:
        if avb_art is not None:
            if args.sparse:
                vb_off = avb_art['vbmeta_offset']
                vb_blob = avb_art['vbmeta_blob']
                vb_padded = vb_blob + b'\x00' * ((-len(vb_blob)) % AVB_BLOCK_SIZE)
                boot_padded = raw_boot + b'\x00' * (vb_off - len(raw_boot))
                gap_blocks = (avb_art['partition_bytes'] - AVB_BLOCK_SIZE - (vb_off + len(vb_padded))) // AVB_BLOCK_SIZE
                tail_block = b'\x00' * (AVB_BLOCK_SIZE - AVB_FOOTER_SIZE) + avb_art['footer_blob']
                sparse_info = write_android_sparse(
                    f,
                    [
                        ('RAW', boot_padded),
                        ('RAW', vb_padded),
                        ('ZERO', gap_blocks),
                        ('RAW', tail_block),
                    ],
                    total_bytes=avb_art['partition_bytes'],
                    block_size=AVB_BLOCK_SIZE,
                )
                raw_partition_sha = _compute_avb_raw_sha256(raw_boot, avb_art)
            else:
                raw_partition_sha = _stream_avb_raw_image(f, raw_boot, avb_art)
        else:
            if args.sparse:
                padded = raw_boot + b'\x00' * ((-len(raw_boot)) % AVB_BLOCK_SIZE)
                sparse_info = write_android_sparse(
                    f,
                    [('RAW', padded)],
                    total_bytes=len(padded),
                    block_size=AVB_BLOCK_SIZE,
                )
            else:
                f.write(raw_boot)

    # Compute exact output file size and SHA-256
    h_out = hashlib.sha256()
    out_bytes = 0
    with args.output.open('rb') as rf:
        while True:
            chunk = rf.read(1024 * 1024)
            if not chunk:
                break
            h_out.update(chunk)
            out_bytes += len(chunk)
    out_sha = h_out.hexdigest()

    report = {
        'firmware_sha256': sha(firmware),
        'payload_sha256': sha(payload),
        'sha256': out_sha,
        'bytes': out_bytes,
        'header_version': args.header_version,
        'payload_crc32': f'{crc:08x}',
        'purpose': pr.get('purpose', 'XNU first entry; no system volume'),
        'hardware_tested': False,
    }
    if avb_art is not None:
        report['raw_boot_bytes'] = len(raw_boot)
        report['raw_boot_sha256'] = raw_boot_sha
        report['avb'] = {
            'partition_name': avb_art['partition_name'],
            'partition_bytes': avb_art['partition_bytes'],
            'original_image_size': avb_art['original_image_size'],
            'vbmeta_offset': avb_art['vbmeta_offset'],
            'vbmeta_size': avb_art['vbmeta_size'],
            'algorithm': avb_art['algorithm'],
            'hash_algorithm': avb_art['hash_algorithm'],
            'salt': avb_art['salt'],
            'digest': avb_art['digest'],
            'public_key_sha256': avb_art['public_key_sha256'],
            'os_version': avb_art['os_version'],
            'security_patch': avb_art['security_patch'],
            'raw_partition_sha256': raw_partition_sha,
        }
    if sparse_info is not None:
        report['sparse'] = True
        report['sparse_info'] = sparse_info
    if pr.get('modem_contract'):
        report['modem_contract'] = pr['modem_contract']
    args.output.with_suffix('.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
