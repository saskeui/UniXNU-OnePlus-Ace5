"""Standalone host-side /var/jb 8-binary deployer, /private/var/mobile sync,
and live CLI smoke runner/parser for OnePlus Ace 5 (SM8650 giulia).

Communicates with Ace 5 via either the USB CDC-ACM debug terminal PTY shell
(`debug_terminal.py` `shell` command framed by GIULIA SHELL BEGIN/END) or SSH
over CDC-NCM `en1`.
"""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import posixpath
import re
import shlex
import struct
import sys
import time

# Mach-O 64-bit ARM64 constants (little-endian magic 0xfeedfacf == bytes cffaedfe).
MACHO_MAGIC_64_BYTES = bytes.fromhex('cffaedfe')
CPU_TYPE_ARM64 = 0x100000c
MH_EXECUTE = 2
MH_DYLIB = 6
LC_CODE_SIGNATURE = 0x1d
LC_VERSION_MIN_IPHONEOS = 0x25
LC_BUILD_VERSION = 0x32
PLATFORM_IOS = 2
PLATFORM_IOSSIMULATOR = 7
CSMAGIC_EMBEDDED_SIGNATURE = 0xfade0cc0
CSMAGIC_CODEDIRECTORY = 0xfade0c02
HASH_ALGORITHMS = {1: 'sha1', 2: 'sha256', 3: 'sha256', 4: 'sha384'}

TARGET_PREFIX = '/var/jb/usr/local'

# Deterministic 8-binary Wave 28/30B layout under /var/jb/usr/local/{bin,lib}.
JB_BINARIES = (
    ('giulia-debugd', f'{TARGET_PREFIX}/bin/giulia-debugd', MH_EXECUTE, 0o755),
    ('giulia-ctl', f'{TARGET_PREFIX}/bin/giulia-ctl', MH_EXECUTE, 0o755),
    ('giulia-gpu-cli', f'{TARGET_PREFIX}/bin/giulia-gpu-cli', MH_EXECUTE, 0o755),
    ('giulia-audio-cli', f'{TARGET_PREFIX}/bin/giulia-audio-cli', MH_EXECUTE, 0o755),
    ('giulia-bt-cli', f'{TARGET_PREFIX}/bin/giulia-bt-cli', MH_EXECUTE, 0o755),
    ('giulia-vpu-cli', f'{TARGET_PREFIX}/bin/giulia-vpu-cli', MH_EXECUTE, 0o755),
    ('libgiulia-vt.dylib', f'{TARGET_PREFIX}/lib/libgiulia-vt.dylib', MH_DYLIB, 0o755),
    ('libgiulia-gpu.dylib', f'{TARGET_PREFIX}/lib/libgiulia-gpu.dylib', MH_DYLIB, 0o755),
)

ALLOWED_REMOTE_PREFIXES = ('/private/var/mobile/', '/var/jb/')
SMOKE_COMMANDS = (
    f'{TARGET_PREFIX}/bin/giulia-ctl status',
    f'{TARGET_PREFIX}/bin/giulia-gpu-cli info',
    f'{TARGET_PREFIX}/bin/giulia-vpu-cli info',
    f'{TARGET_PREFIX}/bin/giulia-audio-cli info',
)

# USB CDC-ACM framing compatible with scripts/debug_terminal.py.
USB_DEBUG_VID = 0x1209
USB_DEBUG_PID = 0x0001
USB_DEBUG_SERIAL = 'ACE5DBG001'
SHELL_BEGIN = b'\r\nGIULIA SHELL BEGIN\r\n'
SHELL_END = b'\r\nGIULIA SHELL END\r\n'

# 12288 raw bytes -> 16384 base64 chars (exact multiple of 4; no mid-stream '=' padding).
B64_CHUNK_RAW_BYTES = 12288
B64_LINE_WIDTH = 76

ANSI_RE = re.compile(r'\x1b\[[0-9;?]*[A-Za-z]')


def _parse_code_signature(signature):
    """Validate Apple EmbeddedSignature superblob and extract 20-byte cdhashes."""
    if len(signature) < 12:
        raise ValueError('Truncated LC_CODE_SIGNATURE superblob')
    magic, length, count = struct.unpack_from('>III', signature)
    if magic != CSMAGIC_EMBEDDED_SIGNATURE or length > len(signature) or 12 + 8 * count > length:
        raise ValueError('Invalid Mach-O code signature superblob')
    cdhashes = []
    for i in range(count):
        slot, offset = struct.unpack_from('>II', signature, 12 + 8 * i)
        if offset < 12 + 8 * count or offset + 8 > length:
            raise ValueError('Invalid Mach-O code signature slot offset')
        blob_magic, blob_size = struct.unpack_from('>II', signature, offset)
        if blob_size < 8 or offset + blob_size > length:
            raise ValueError('Invalid Mach-O code signature blob size')
        if slot == 0 or 0x1000 <= slot <= 0x1005:
            if blob_magic != CSMAGIC_CODEDIRECTORY or blob_size < 44:
                raise ValueError('Invalid Mach-O CodeDirectory blob')
            hash_type = signature[offset + 37]
            alg = HASH_ALGORITHMS.get(hash_type)
            if not alg:
                raise ValueError(f'Unsupported CodeDirectory hash type: {hash_type}')
            cdhash = hashlib.new(alg, signature[offset:offset + blob_size]).digest()[:20]
            cdhashes.append(cdhash.hex())
    if not cdhashes:
        raise ValueError('Mach-O binary has no embedded CodeDirectory signature')
    return cdhashes


def validate_arm64_macho(data, expected_filetype=None, name='<binary>'):
    """Validate a thin, signed, 64-bit ARM64 iOS Mach-O binary."""
    if len(data) < 32 or data[:4] != MACHO_MAGIC_64_BYTES:
        raise ValueError(f'{name}: expected 64-bit ARM64 Mach-O magic 0xcffaedfe')
    cputype, cpusubtype, filetype, ncmds, sizeofcmds, _flags = struct.unpack_from('<6I', data, 4)
    if cputype != CPU_TYPE_ARM64 or (cpusubtype & 0xffffff) != 0:
        raise ValueError(f'{name}: expected thin ARM64 (cputype=0x{cputype:x}, subtype=0x{cpusubtype:x})')
    if filetype not in (MH_EXECUTE, MH_DYLIB):
        raise ValueError(f'{name}: unsupported Mach-O filetype {filetype}')
    if expected_filetype is not None and filetype != expected_filetype:
        raise ValueError(f'{name}: expected Mach-O filetype {expected_filetype}, got {filetype}')
    if ncmds > 4096 or 32 + sizeofcmds > len(data):
        raise ValueError(f'{name}: invalid Mach-O load command table bounds')

    at = 32
    end = 32 + sizeofcmds
    signature = None
    platform = None
    for _ in range(ncmds):
        if at + 8 > end:
            raise ValueError(f'{name}: truncated Mach-O load command')
        cmd, cmdsize = struct.unpack_from('<II', data, at)
        if cmdsize < 8 or at + cmdsize > end:
            raise ValueError(f'{name}: invalid Mach-O load command size')
        if cmd == LC_CODE_SIGNATURE:
            if cmdsize != 16 or signature is not None:
                raise ValueError(f'{name}: malformed LC_CODE_SIGNATURE command')
            dataoff, datasize = struct.unpack_from('<II', data, at + 8)
            if dataoff + datasize > len(data):
                raise ValueError(f'{name}: LC_CODE_SIGNATURE out of bounds')
            signature = data[dataoff:dataoff + datasize]
        elif cmd == LC_BUILD_VERSION:
            if cmdsize < 24 or platform is not None:
                raise ValueError(f'{name}: malformed LC_BUILD_VERSION command')
            platform = struct.unpack_from('<I', data, at + 8)[0]
        elif cmd == LC_VERSION_MIN_IPHONEOS:
            if cmdsize < 16 or platform is not None:
                raise ValueError(f'{name}: malformed LC_VERSION_MIN_IPHONEOS command')
            platform = PLATFORM_IOS
        at += cmdsize

    if at != end:
        raise ValueError(f'{name}: load commands did not align with sizeofcmds')
    if platform not in (PLATFORM_IOS, PLATFORM_IOSSIMULATOR):
        raise ValueError(f'{name}: expected iOS ARM64 Mach-O platform (got {platform})')
    if signature is None:
        raise ValueError(f'{name}: missing LC_CODE_SIGNATURE (unsigned binary)')
    cdhashes = _parse_code_signature(signature)
    return {
        'macho_magic': '0xcffaedfe',
        'cputype': f'0x{cputype:x}',
        'filetype': 'MH_EXECUTE' if filetype == MH_EXECUTE else 'MH_DYLIB',
        'platform': platform,
        'size': len(data),
        'sha256': hashlib.sha256(data).hexdigest(),
        'cdhashes': cdhashes,
    }


def _load_sha256sums(src_dir):
    """Load optional SHA256SUMS.txt mapping basename -> expected sha256 hex."""
    sums_path = src_dir / 'SHA256SUMS.txt'
    if not sums_path.is_file():
        return {}
    mapping = {}
    for line in sums_path.read_text(encoding='utf-8').splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        parts = stripped.split()
        if len(parts) < 2 or not re.fullmatch(r'[0-9a-fA-F]{64}', parts[0]):
            raise ValueError(f'Malformed SHA256SUMS.txt line: {line}')
        mapping[posixpath.basename(parts[1].replace('\\', '/'))] = parts[0].lower()
    return mapping


def build_stage_plan(src_dir):
    """Validate all 8 binaries in src_dir and build a deterministic stage plan."""
    src_path = Path(src_dir)
    if not src_path.is_dir():
        raise ValueError(f'Source directory does not exist: {src_path}')
    sums = _load_sha256sums(src_path)
    entries = []
    total_bytes = 0
    for name, target_path, expected_type, mode in JB_BINARIES:
        file_path = src_path / name
        if file_path.is_symlink() or not file_path.is_file():
            raise ValueError(f'Missing or non-regular required binary: {file_path}')
        data = file_path.read_bytes()
        meta = validate_arm64_macho(data, expected_filetype=expected_type, name=name)
        if name in sums and meta['sha256'] != sums[name]:
            raise ValueError(f'{name}: SHA256SUMS.txt mismatch (expected {sums[name]}, got {meta["sha256"]})')
        total_bytes += meta['size']
        entries.append({
            'name': name,
            'src_path': file_path.as_posix(),
            'target_path': target_path,
            'mode': f'0{mode:o}',
            **meta,
        })
    return {
        'schema': 1,
        'purpose': 'giulia-var-jb-stage-plan',
        'target_prefix': TARGET_PREFIX,
        'verified_count': len(entries),
        'total_bytes': total_bytes,
        'sha256sums_checked': bool(sums),
        'binaries': entries,
    }


def validate_remote_path(dest):
    """Enforce that dest stays strictly under /private/var/mobile/ or /var/jb/."""
    if not isinstance(dest, str) or not dest:
        raise ValueError('Remote destination path must be non-empty')
    if '\\' in dest or any(ord(c) < 32 or ord(c) == 127 for c in dest):
        raise ValueError(f'Remote path contains illegal characters: {dest!r}')
    if not dest.startswith('/'):
        raise ValueError(f'Remote path must be absolute: {dest}')
    if dest.endswith('/'):
        raise ValueError(f'Remote path must name a file, not a directory: {dest}')
    raw_segments = dest.split('/')[1:]
    if any(seg in ('', '.', '..') for seg in raw_segments):
        raise ValueError(f'Remote path contains empty or traversal segments: {dest}')
    normalized = posixpath.normpath(dest)
    if normalized != dest:
        raise ValueError(f'Remote path is not canonical: {dest}')
    if not any(dest.startswith(prefix) and len(dest) > len(prefix) for prefix in ALLOWED_REMOTE_PREFIXES):
        raise ValueError(
            f'Remote path must stay strictly under /private/var/mobile/ or /var/jb/: {dest}'
        )
    return dest


def _wrap_b64_lines(raw_bytes):
    """Yield (chunk_index, wrapped_b64_text) with fixed 76-char lines."""
    for idx, offset in enumerate(range(0, len(raw_bytes), B64_CHUNK_RAW_BYTES)):
        chunk = raw_bytes[offset:offset + B64_CHUNK_RAW_BYTES]
        encoded = base64.b64encode(chunk).decode('ascii')
        lines = [encoded[i:i + B64_LINE_WIDTH] for i in range(0, len(encoded), B64_LINE_WIDTH)]
        yield idx, '\n'.join(lines)


def _posix_preamble(title):
    return [
        '#!/bin/sh',
        'set -eu',
        '',
        f'# {title}',
        '# Deterministic POSIX sh script (safe for Ace 5 PTY shell & SSH over CDC-NCM en1).',
        '',
        '_giulia_b64_mode=""',
        '_giulia_sha_mode=""',
        '_giulia_tmp=""',
        '',
        'giulia_cleanup() {',
        '    if [ -n "$_giulia_tmp" ] && [ -e "$_giulia_tmp" ]; then',
        '        rm -f "$_giulia_tmp"',
        '    fi',
        '}',
        'trap giulia_cleanup EXIT INT TERM',
        '',
        'giulia_detect_tools() {',
        '    if printf "QQ==" | base64 -d >/dev/null 2>&1; then',
        '        _giulia_b64_mode="gnu"',
        '    elif printf "QQ==" | base64 -D >/dev/null 2>&1; then',
        '        _giulia_b64_mode="bsd"',
        '    elif command -v openssl >/dev/null 2>&1; then',
        '        _giulia_b64_mode="openssl"',
        '    else',
        '        echo "FAIL: no base64 decoder found" >&2',
        '        exit 1',
        '    fi',
        '    if command -v sha256sum >/dev/null 2>&1; then',
        '        _giulia_sha_mode="sha256sum"',
        '    elif command -v shasum >/dev/null 2>&1; then',
        '        _giulia_sha_mode="shasum"',
        '    elif command -v openssl >/dev/null 2>&1; then',
        '        _giulia_sha_mode="openssl"',
        '    else',
        '        echo "FAIL: no sha256 tool found" >&2',
        '        exit 1',
        '    fi',
        '}',
        '',
        'giulia_decode_b64() {',
        '    case "$_giulia_b64_mode" in',
        '        gnu) base64 -d ;;',
        '        bsd) base64 -D ;;',
        '        openssl) openssl base64 -d ;;',
        '    esac',
        '}',
        '',
        'giulia_verify_sha256() {',
        '    _expected="$1"',
        '    _path="$2"',
        '    case "$_giulia_sha_mode" in',
        '        sha256sum) _got="$(sha256sum "$_path" | awk \'{print $1}\')" ;;',
        '        shasum) _got="$(shasum -a 256 "$_path" | awk \'{print $1}\')" ;;',
        '        openssl) _got="$(openssl dgst -sha256 "$_path" | awk \'{print $NF}\')" ;;',
        '    esac',
        '    if [ "$_got" != "$_expected" ]; then',
        '        echo "FAIL: sha256 mismatch for $_path (expected=$_expected got=$_got)" >&2',
        '        return 1',
        '    fi',
        '}',
        '',
        'giulia_install_begin() {',
        '    _target="$1"',
        '    _dir="$(dirname "$_target")"',
        '    mkdir -p "$_dir"',
        '    _giulia_tmp="${_target}.tmp.$$"',
        '    rm -f "$_giulia_tmp"',
        '    : > "$_giulia_tmp"',
        '}',
        '',
        'giulia_install_finish() {',
        '    _target="$1"',
        '    _expected="$2"',
        '    _mode="$3"',
        '    giulia_verify_sha256 "$_expected" "$_giulia_tmp"',
        '    chmod "$_mode" "$_giulia_tmp"',
        '    mv -f "$_giulia_tmp" "$_target"',
        '    _giulia_tmp=""',
        '    echo "OK: $_target ($_mode $_expected)"',
        '}',
        '',
        'giulia_detect_tools',
        '',
    ]


def _append_file_transfer_block(lines, file_idx, raw_bytes, target_path, expected_sha256, mode_str):
    q_target = shlex.quote(target_path)
    q_sha = shlex.quote(expected_sha256)
    q_mode = shlex.quote(mode_str)
    lines.append(f'giulia_install_begin {q_target}')
    if raw_bytes:
        for chunk_idx, b64_text in _wrap_b64_lines(raw_bytes):
            marker = f'__GIULIA_B64_{file_idx}_{chunk_idx}__'
            lines.append(f'giulia_decode_b64 <<\'{marker}\' >> "$_giulia_tmp"')
            lines.append(b64_text)
            lines.append(marker)
    lines.append(f'giulia_install_finish {q_target} {q_sha} {q_mode}')
    lines.append('')


def generate_installer_script(src_dir):
    """Validate 8 binaries and emit a deterministic POSIX sh installer."""
    plan = build_stage_plan(src_dir)
    lines = _posix_preamble('Giulia /var/jb 8-binary deterministic installer')
    lines.append(f'mkdir -p {shlex.quote(TARGET_PREFIX + "/bin")} {shlex.quote(TARGET_PREFIX + "/lib")}')
    lines.append('')
    for idx, entry in enumerate(plan['binaries']):
        raw_bytes = Path(entry['src_path']).read_bytes()
        _append_file_transfer_block(
            lines, idx, raw_bytes, entry['target_path'], entry['sha256'], entry['mode']
        )
    lines.append('echo "GIULIA_JB_INSTALL_OK count=8"')
    return '\n'.join(lines) + '\n', plan


def generate_mobile_push_script(local_file, remote_dest, mode='0644'):
    """Emit a verified deterministic POSIX sh transfer snippet for /private/var/mobile or /var/jb."""
    local_path = Path(local_file)
    if local_path.is_symlink() or not local_path.is_file():
        raise ValueError(f'Local file does not exist or is not a regular file: {local_path}')
    if not re.fullmatch(r'0?[0-7]{3}', mode):
        raise ValueError(f'Invalid octal file mode: {mode}')
    norm_mode = mode if len(mode) == 4 else '0' + mode
    clean_dest = validate_remote_path(remote_dest)
    raw_bytes = local_path.read_bytes()
    sha256 = hashlib.sha256(raw_bytes).hexdigest()
    lines = _posix_preamble(f'Giulia verified push to {clean_dest}')
    _append_file_transfer_block(lines, 0, raw_bytes, clean_dest, sha256, norm_mode)
    lines.append(f'echo {shlex.quote("GIULIA_PUSH_OK " + clean_dest + " " + sha256)}')
    return '\n'.join(lines) + '\n', {'dest': clean_dest, 'size': len(raw_bytes), 'sha256': sha256, 'mode': norm_mode}


def _strip_ansi(text):
    return ANSI_RE.sub('', text.replace('\r', ''))


def _parse_kv_int(val):
    return int(val, 16) if val.lower().startswith('0x') else int(val, 10)


def parse_smoke_log(log_text, log_path='<memory>'):
    """Parse live output of giulia-ctl status, giulia-gpu-cli info, giulia-vpu-cli info,
    and giulia-audio-cli info into a structured JSON health report.
    """
    clean = _strip_ansi(log_text)
    lines = clean.splitlines()

    ctl = {
        'present': False,
        'ok': False,
        'machine': None,
        'darwin_release': None,
        'darwin_build': None,
        'cpus_active': None,
        'cpus_total': None,
        'memory_mib': None,
        'memory_bytes': None,
        'uptime_s': None,
        'cpu_profile_id': None,
        'cpu_profile_name': None,
        'services': {},
        'services_online': None,
        'services_total': None,
        'error': None,
    }
    gpu = {'present': False, 'ok': False, 'error': None, 'fields': {}}
    vpu = {'present': False, 'ok': False, 'error': None, 'fields': {}}
    audio = {'present': False, 'ok': False, 'error': None, 'fields': {}}

    section = None
    for raw_line in lines:
        line = raw_line.strip()
        if not line:
            continue

        if line == 'giulia-ctl status:':
            ctl['present'] = True
            section = 'ctl_status'
            continue
        if line == 'giulia-ctl services:':
            ctl['present'] = True
            section = 'ctl_services'
            continue
        if line == 'giulia-gpu-cli info:':
            gpu['present'] = True
            section = 'gpu_info'
            continue
        if line == 'giulia-vpu-cli info:':
            vpu['present'] = True
            section = 'vpu_info'
            continue

        if line.startswith('giulia-audio-cli:'):
            audio['present'] = True
            section = None
            m = re.match(
                r'^giulia-audio-cli:\s+abi=(\d+)\s+rate=(\d+)\s+ch=(\d+)\s+bits=(\d+)\s+'
                r'period=(\d+)\s+ring=(\d+)\s+shm=(\d+)\s+max_gain=(\d+)%\s+gain=(\d+)%\s+'
                r'mask=(\d+)\s+automute=(\d+)ms\s+flags=(.+?)\s+'
                r'smmu_cb=(\d+)\s+smmu_fsr=(0x[0-9a-fA-F]+)\s+played=(\d+)\s+underruns=(\d+)\s+'
                r'last_err=(-?\d+)$',
                line,
            )
            if m:
                flags_raw = m.group(12).strip()
                bracket = re.match(r'^(0x[0-9a-fA-F]+)\[(.*)\]$', flags_raw)
                if bracket:
                    flags_hex = bracket.group(1)
                    flag_names = [tok for tok in bracket.group(2).split() if tok]
                else:
                    flags_hex = None
                    flag_names = [] if flags_raw in ('', 'none') else flags_raw.split()
                last_err = int(m.group(17))
                audio['fields'] = {
                    'abi': int(m.group(1)),
                    'rate': int(m.group(2)),
                    'ch': int(m.group(3)),
                    'bits': int(m.group(4)),
                    'period': int(m.group(5)),
                    'ring': int(m.group(6)),
                    'shm': int(m.group(7)),
                    'max_gain_pct': int(m.group(8)),
                    'gain_pct': int(m.group(9)),
                    'mask': int(m.group(10)),
                    'automute_ms': int(m.group(11)),
                    'flags_raw': flags_raw,
                    'flags_hex': flags_hex,
                    'flags': flag_names,
                    'smmu_cb': int(m.group(13)),
                    'smmu_fsr': m.group(14).lower(),
                    'played': int(m.group(15)),
                    'underruns': int(m.group(16)),
                    'last_error': last_err,
                }
                audio['ok'] = (last_err == 0 and audio['error'] is None)
            continue

        # Capture FAIL lines for any of the four tools.
        if line.startswith('FAIL:'):
            if 'GiuliaGPU' in line or 'GET_PARAM' in line or 'GPU ' in line:
                gpu['present'] = True
                gpu['error'] = line
                gpu['ok'] = False
            elif 'GiuliaVPU' in line or 'GVU_SEL_GET_CAPS' in line:
                vpu['present'] = True
                vpu['error'] = line
                vpu['ok'] = False
            elif 'GiuliaAudio' in line or 'GET_INFO' in line:
                audio['present'] = True
                audio['error'] = line
                audio['ok'] = False
            elif 'hw.giulia_cpu_profile' in line:
                ctl['present'] = True
                ctl['error'] = line
                ctl['ok'] = False
            section = None
            continue

        if section == 'ctl_status':
            m = re.match(r'^([A-Za-z0-9_]+)\s*=\s*(.+)$', line)
            if not m:
                section = None
            else:
                key, val = m.group(1), m.group(2).strip()
                if key == 'machine':
                    ctl['machine'] = val
                elif key == 'darwin':
                    dm = re.match(r'^(\S+)\s+\(build\s+([^)]+)\)$', val)
                    if dm:
                        ctl['darwin_release'] = dm.group(1)
                        ctl['darwin_build'] = dm.group(2)
                    else:
                        ctl['darwin_release'] = val
                elif key == 'cpus':
                    cm = re.match(r'^(\d+)/(\d+)\s+active$', val)
                    if cm:
                        ctl['cpus_active'] = int(cm.group(1))
                        ctl['cpus_total'] = int(cm.group(2))
                elif key == 'memory':
                    mm = re.match(r'^(\d+)\s+MiB\s+\((\d+)\s+bytes\)$', val)
                    if mm:
                        ctl['memory_mib'] = int(mm.group(1))
                        ctl['memory_bytes'] = int(mm.group(2))
                elif key == 'uptime':
                    um = re.match(r'^(\d+)\s+s$', val)
                    if um:
                        ctl['uptime_s'] = int(um.group(1))
                elif key == 'cpu_profile':
                    pm = re.match(r'^(-?\d+)\s+\(([^)]+)\)$', val)
                    if pm:
                        ctl['cpu_profile_id'] = int(pm.group(1))
                        ctl['cpu_profile_name'] = pm.group(2)
                    else:
                        ctl['cpu_profile_name'] = val
                continue

        if section == 'ctl_services':
            sm = re.match(r'^summary:\s+(\d+)/(\d+)\s+Giulia IOKit services online$', line)
            if sm:
                ctl['services_online'] = int(sm.group(1))
                ctl['services_total'] = int(sm.group(2))
                section = None
                continue
            svcm = re.match(r'^([A-Za-z0-9_]+)\s+(ONLINE|absent)$', line)
            if svcm:
                ctl['services'][svcm.group(1)] = svcm.group(2)
                continue
            section = None

        if section == 'gpu_info':
            gm = re.match(r'^([A-Za-z0-9_]+)\s*=\s*(.+)$', line)
            if not gm:
                section = None
            else:
                key, val = gm.group(1), gm.group(2).strip()
                if key == 'rev_id':
                    rm = re.match(r'^(0x[0-9a-fA-F]+)\s+\(([^)]+)\)$', val)
                    if rm:
                        gpu['fields']['rev_id'] = rm.group(1).lower()
                        gpu['fields']['rev_name'] = rm.group(2)
                    else:
                        gpu['fields']['rev_id'] = val
                elif key in ('gmem_size', 'timestamp'):
                    pm = re.match(r'^(0x[0-9a-fA-F]+)\s+\((\d+)\s+(?:bytes|ticks)\)$', val)
                    if pm:
                        gpu['fields'][key] = pm.group(1).lower()
                        gpu['fields'][f'{key}_num'] = int(pm.group(2))
                    else:
                        gpu['fields'][key] = val
                elif val.lower().startswith('0x'):
                    gpu['fields'][key] = val.lower()
                elif re.fullmatch(r'-?\d+', val):
                    gpu['fields'][key] = int(val)
                else:
                    gpu['fields'][key] = val
                continue

        if section == 'vpu_info':
            vm = re.match(r'^([A-Za-z0-9_]+)\s*=\s*(.+)$', line)
            if not vm:
                section = None
            else:
                key, val = vm.group(1), vm.group(2).strip()
                if key == 'caps_flags':
                    cm = re.match(r'^(0x[0-9a-fA-F]+)\s+\(([^)]+)\)$', val)
                    if cm:
                        vpu['fields']['caps_flags'] = cm.group(1).lower()
                        caps = {}
                        for item in cm.group(2).split():
                            if '=' in item:
                                ck, cv = item.split('=', 1)
                                caps[ck] = bool(int(cv)) if cv.isdigit() else cv
                        vpu['fields']['caps'] = caps
                    else:
                        vpu['fields']['caps_flags'] = val
                elif key == 'max_resolution':
                    rm = re.match(r'^(\d+)x(\d+)$', val)
                    if rm:
                        vpu['fields']['max_width'] = int(rm.group(1))
                        vpu['fields']['max_height'] = int(rm.group(2))
                    else:
                        vpu['fields']['max_resolution'] = val
                elif key == 'sessions':
                    sm = re.match(r'^(\d+)/(\d+)$', val)
                    if sm:
                        vpu['fields']['active_sessions'] = int(sm.group(1))
                        vpu['fields']['max_sessions'] = int(sm.group(2))
                    else:
                        vpu['fields']['sessions'] = val
                elif val.lower().startswith('0x'):
                    vpu['fields'][key] = val.lower()
                elif re.fullmatch(r'-?\d+', val):
                    vpu['fields'][key] = int(val)
                else:
                    vpu['fields'][key] = val
                continue

    if ctl['present'] and ctl['error'] is None:
        if ctl['services_online'] is not None:
            ctl['ok'] = ctl['services_online'] > 0
        elif ctl['services']:
            ctl['ok'] = any(v == 'ONLINE' for v in ctl['services'].values())
        else:
            ctl['ok'] = ctl['machine'] is not None

    if gpu['present'] and gpu['error'] is None and 'abi_version' in gpu['fields']:
        gpu['ok'] = True
    if vpu['present'] and vpu['error'] is None and 'abi_version' in vpu['fields']:
        vpu['ok'] = True

    components = {'ctl': ctl, 'gpu': gpu, 'vpu': vpu, 'audio': audio}
    errors = [f'{name}: {comp["error"]}' for name, comp in components.items() if comp['error']]
    present_count = sum(1 for comp in components.values() if comp['present'])
    ok_count = sum(1 for comp in components.values() if comp['ok'])
    return {
        'schema': 1,
        'purpose': 'giulia-smoke-health-report',
        'log_file': str(log_path),
        'healthy': ok_count == len(components),
        'summary': {
            'components_present': present_count,
            'components_ok': ok_count,
            'total_components': len(components),
            'errors': errors,
        },
        'components': components,
    }


def _find_usb_debug_port(ports):
    matched = [
        p.device for p in ports
        if getattr(p, 'vid', None) == USB_DEBUG_VID
        and getattr(p, 'pid', None) == USB_DEBUG_PID
        and getattr(p, 'serial_number', None) == USB_DEBUG_SERIAL
    ]
    if len(matched) != 1:
        raise ValueError('No unique Ace 5 USB CDC-ACM debug port (ACE5DBG001) online')
    return matched[0]


def send_script_over_pty(serial_conn, script_text, timeout=30.0, now=time.monotonic, sleep=time.sleep):
    """Enter the Ace 5 debug PTY shell, stream script_text line-by-line, and return output."""
    serial_conn.write(b'shell\n')
    buf = b''
    deadline = now() + timeout
    in_shell = False
    while now() < deadline:
        waiting = getattr(serial_conn, 'in_waiting', 0)
        chunk = serial_conn.read(waiting if waiting else 4096)
        if chunk:
            buf += chunk
            if SHELL_BEGIN in buf:
                in_shell = True
                buf = buf.split(SHELL_BEGIN, 1)[1]
                break
        sleep(0.01)
    if not in_shell:
        raise TimeoutError('Timed out waiting for GIULIA SHELL BEGIN')

    for line in script_text.splitlines():
        payload = (line + '\n').encode('utf-8')
        serial_conn.write(payload)
        sleep(0.005)

    serial_conn.write(b'\nexit\n')
    output = bytearray(buf)
    while now() < deadline:
        waiting = getattr(serial_conn, 'in_waiting', 0)
        chunk = serial_conn.read(waiting if waiting else 4096)
        if chunk:
            output.extend(chunk)
            if SHELL_END in output:
                raw_out = bytes(output).split(SHELL_END, 1)[0]
                return raw_out.decode('utf-8', errors='replace')
        sleep(0.01)
    serial_conn.write(b'\x1d')
    raise TimeoutError('Timed out waiting for GIULIA SHELL END')


def _cmd_stage_plan(args):
    plan = build_stage_plan(args.src)
    rendered = json.dumps(plan, indent=2) + '\n'
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(rendered, encoding='utf-8', newline='\n')
    else:
        sys.stdout.write(rendered)
    return 0


def _cmd_emit_installer(args):
    script, plan = generate_installer_script(args.src)
    if args.out == '-':
        sys.stdout.write(script)
    else:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(script, encoding='utf-8', newline='\n')
        print(f'Emitted {out_path} ({plan["verified_count"]} binaries, {plan["total_bytes"]} bytes)')
    return 0


def _cmd_emit_mobile_push(args):
    script, meta = generate_mobile_push_script(args.file, args.dest, mode=args.mode)
    if args.out == '-':
        sys.stdout.write(script)
    else:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(script, encoding='utf-8', newline='\n')
        print(f'Emitted {out_path} -> {meta["dest"]} ({meta["size"]} bytes, sha256={meta["sha256"]})')
    return 0


def _cmd_parse_smoke(args):
    log_path = Path(args.log_file)
    if not log_path.is_file():
        raise ValueError(f'Smoke log file not found: {log_path}')
    report = parse_smoke_log(log_path.read_text(encoding='utf-8', errors='replace'), log_path=log_path.as_posix())
    rendered = json.dumps(report, indent=2) + '\n'
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(rendered, encoding='utf-8', newline='\n')
    else:
        sys.stdout.write(rendered)
    if args.strict and not report['healthy']:
        return 1
    return 0


def _cmd_pty_send(args):
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        print('Install optional dependency: python -m pip install pyserial==3.5', file=sys.stderr)
        return 2
    script_path = Path(args.script)
    if not script_path.is_file():
        raise ValueError(f'Script file not found: {script_path}')
    port = args.port or _find_usb_debug_port(list(list_ports.comports()))
    with serial.Serial(port, 115200, timeout=0, write_timeout=2) as conn:
        output = send_script_over_pty(conn, script_path.read_text(encoding='utf-8'), timeout=args.timeout)
    if args.log_out:
        out_path = Path(args.log_out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(output, encoding='utf-8', newline='\n')
    sys.stdout.write(output)
    return 0


def build_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='subcommand', required=True)

    p_plan = sub.add_parser('stage-plan', help='Validate 8 signed ARM64 binaries and emit JSON install plan')
    p_plan.add_argument('--src', required=True, help='Directory containing the 8 built ARM64 binaries')
    p_plan.add_argument('--out', help='Optional JSON output file (defaults to stdout)')
    p_plan.set_defaults(func=_cmd_stage_plan)

    p_inst = sub.add_parser('emit-installer', help='Emit self-contained deterministic POSIX sh installer')
    p_inst.add_argument('--src', required=True, help='Directory containing the 8 built ARM64 binaries')
    p_inst.add_argument('--out', required=True, help='Output shell script path (or - for stdout)')
    p_inst.set_defaults(func=_cmd_emit_installer)

    p_push = sub.add_parser('emit-mobile-push', help='Emit verified push snippet under /private/var/mobile or /var/jb')
    p_push.add_argument('--file', required=True, help='Local source file path')
    p_push.add_argument('--dest', required=True, help='Remote destination path under /private/var/mobile/ or /var/jb/')
    p_push.add_argument('--out', required=True, help='Output shell script path (or - for stdout)')
    p_push.add_argument('--mode', default='0644', help='Octal target permissions (default: 0644)')
    p_push.set_defaults(func=_cmd_emit_mobile_push)

    p_smoke = sub.add_parser('parse-smoke', help='Parse live CLI smoke log into structured JSON health report')
    p_smoke.add_argument('log_file', help='Path to captured smoke log')
    p_smoke.add_argument('--out', help='Optional JSON output file (defaults to stdout)')
    p_smoke.add_argument('--strict', action='store_true', help='Exit 1 if any of the 4 components is unhealthy')
    p_smoke.set_defaults(func=_cmd_parse_smoke)

    p_pty = sub.add_parser('pty-send', help='Stream a shell script over USB CDC-ACM PTY (requires pyserial)')
    p_pty.add_argument('--script', required=True, help='Shell script to run inside Ace 5 PTY')
    p_pty.add_argument('--port', help='Optional serial port (auto-detects ACE5DBG001 if omitted)')
    p_pty.add_argument('--timeout', type=float, default=60.0, help='Seconds to wait for PTY execution')
    p_pty.add_argument('--log-out', help='Optional file to save raw PTY output')
    p_pty.set_defaults(func=_cmd_pty_send)

    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except (OSError, ValueError, TimeoutError) as err:
        print(f'Error: {err}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
