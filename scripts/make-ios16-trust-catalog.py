"""Extract pinned firmware trust caches and audit every staged application."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import plistlib
import re
import struct
import zipfile
from ios16_trust_catalog import build_v2_module, im4p_payload, modules, code_hashes


def load_jb_manifest(path):
    """Validate a schema-1 giulia-jb-rootless CDHash manifest for v2 trust-cache appending."""
    raw = Path(path).read_bytes()
    manifest_sha = hashlib.sha256(raw).hexdigest()
    data = json.loads(raw.decode('utf-8'))
    if (data.get('schema') != 1 or data.get('purpose') != 'giulia-jb-rootless'
            or data.get('build') != '20H392' or data.get('prefix') != '/private/var/jb'):
        raise ValueError('Expected schema-1 giulia-jb-rootless manifest for 20H392')
    files = data.get('files')
    if not isinstance(files, dict):
        raise ValueError('Invalid JB manifest files inventory')
    dedup = {}
    for guest_path, rec in files.items():
        if (not isinstance(guest_path, str) or '\x00' in guest_path
                or not guest_path.startswith('/private/var/jb/')
                or '..' in PurePosixPath(guest_path).parts):
            raise ValueError(f'JB manifest path outside /private/var/jb: {guest_path!r}')
        if not isinstance(rec, dict) or not re.fullmatch('[0-9a-f]{64}', rec.get('sha256', '')):
            raise ValueError(f'Invalid sha256 in JB manifest for {guest_path}')
        entries = rec.get('cdhash_entries')
        if not isinstance(entries, list) or not entries:
            raise ValueError(f'Missing cdhash_entries in JB manifest for {guest_path}')
        for item in entries:
            cdhex = item.get('cdhash', '') if isinstance(item, dict) else ''
            htype = item.get('hash_type') if isinstance(item, dict) else None
            if not re.fullmatch('[0-9a-f]{40}', cdhex) or not isinstance(htype, int) or not 1 <= htype <= 4:
                raise ValueError(f'Invalid cdhash entry in JB manifest for {guest_path}')
            cdbytes = bytes.fromhex(cdhex)
            prev = dedup.get(cdbytes)
            if prev is not None and prev != htype:
                raise ValueError(f'Conflicting hash_type for cdhash {cdhex}')
            dedup[cdbytes] = htype
    return {
        'sha256': manifest_sha,
        'files': len(files),
        'entries': [{'cdhash': h, 'hash_type': dedup[h]} for h in sorted(dedup)],
    }


def append_jb_trust_module(payloads, sources, existing_hashes, jb_manifest_path):
    """Optionally append a deterministic Apple v2 trust-cache module for /var/jb binaries."""
    loaded = load_jb_manifest(jb_manifest_path)
    new_entries = [e for e in loaded['entries'] if e['cdhash'] not in existing_hashes]
    if new_entries:
        jb_payload = build_v2_module(new_entries)
        checked = modules(struct.pack('<II', 1, 8) + jb_payload)[0]
        payloads.append(jb_payload)
        sources.append({
            'component': 'GiuliaRootlessJBTrustCache',
            'path': Path(jb_manifest_path).name,
            'sha256': loaded['sha256'],
            'uuid': checked['uuid'],
            'entries': checked['entries'],
        })
    return {
        'jb_manifest_sha256': loaded['sha256'],
        'jb_files': loaded['files'],
        'jb_added_hashes': len(new_entries),
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--ipsw', type=Path, required=True)
    p.add_argument('--root', type=Path, required=True)
    p.add_argument('--root-report', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--jb-manifest', type=Path,
                   help='Optional schema-1 giulia-jb-rootless manifest to append as a v2 trust-cache module')
    a = p.parse_args()
    expected = json.loads((Path(__file__).resolve().parents[1]/'ios16/firmware.json').read_text())
    def sha(path):
        with path.open('rb') as stream: return hashlib.file_digest(stream, 'sha256').hexdigest()
    if a.ipsw.stat().st_size != expected['bytes'] or sha(a.ipsw) != expected['sha256']:
        raise ValueError('IPSW identity mismatch')
    root = json.loads(a.root_report.read_text())
    if root['build'] != expected['build'] or a.root.stat().st_size != root['bytes'] or sha(a.root) != root['sha256']:
        raise ValueError('Root identity mismatch')
    payloads = []; sources = []
    with zipfile.ZipFile(a.ipsw) as archive:
        manifest = plistlib.loads(archive.read('BuildManifest.plist'))
        identities = [i for i in manifest['BuildIdentities'] if i['Info']['DeviceClass'] == expected['device_class']
                      and i['Info']['RestoreBehavior'] == 'Erase']
        if len(identities) != 1: raise ValueError('Ambiguous restore identity')
        for key, kind in (('StaticTrustCache',b'trst'), ('Cryptex1,SystemTrustCache',b'trcs'), ('Cryptex1,AppTrustCache',b'trca')):
            path = identities[0]['Manifest'][key]['Info']['Path']
            data = archive.read(path); payload = im4p_payload(data, kind)
            checked = modules(struct.pack('<II', 1, 8)+payload)[0]
            payloads.append(payload)
            sources.append({'component':key, 'path':path, 'sha256':hashlib.sha256(data).hexdigest(),
                            'uuid':checked['uuid'], 'entries':checked['entries']})
    official_hashes = {
        h for payload in payloads
        for m in modules(struct.pack('<II', 1, 8)+payload)
        for h in m['hashes']
    }
    jb_info = None
    if a.jb_manifest:
        jb_info = append_jb_trust_module(payloads, sources, official_hashes, a.jb_manifest)
    offset = 4+4*len(payloads); offsets = []
    for payload in payloads:
        offsets.append(offset); offset += len(payload)
    bundle = struct.pack('<I'+'I'*len(offsets), len(offsets), *offsets)+b''.join(payloads)
    hashes = {h for m in modules(bundle) for h in m['hashes']}
    import pytsk3
    fs = pytsk3.FS_Info(pytsk3.Img_Info(str(a.root)))
    def read(path):
        f = fs.open(path)
        if f.info.meta.size > 128*1024**2: raise ValueError('Unexpected application size')
        return f.read_random(0, f.info.meta.size)
    staged = '/private/var/staged_system_apps'; applications = []
    for entry in fs.open_dir(staged):
        name = entry.info.name.name.decode()
        if not name.endswith('.app'): continue
        path = staged+'/'+name
        info = plistlib.loads(read(path+'/Info.plist'))
        executable = info['CFBundleExecutable']
        if '/' in executable: raise ValueError('Unexpected executable name')
        cdhashes = code_hashes(read(path+'/'+executable))
        if not all(h in official_hashes for h in cdhashes): raise ValueError(f'Untrusted staged executable: {name}')
        applications.append({'path':path, 'bundle_id':info['CFBundleIdentifier'],
                             'cdhashes':[h.hex() for h in cdhashes], 'all_hashes_present':True})
    if len(applications) != 32: raise ValueError('Staged app inventory changed')
    a.out.mkdir(parents=True, exist_ok=False)
    (a.out/'kernel.macho.trustcache').write_bytes(bundle)
    report = {'build':expected['build'], 'source_ipsw_sha256':expected['sha256'],
              'audited_root_sha256':root['sha256'], 'sha256':hashlib.sha256(bundle).hexdigest(),
              'bytes':len(bundle), 'modules':sources, 'unique_hashes':len(hashes),
              'staged_applications':sorted(applications, key=lambda app: app['path']),
              'query_only':True, 'hardware_verified':False}
    if jb_info is not None:
        report['jb_rootless_trust'] = jb_info
    (a.out/'trust-catalog.json').write_text(json.dumps(report, indent=2)+'\n')
    print(f'Official trust catalogue: {len(hashes)} unique hashes; all {len(applications)} staged applications match')


if __name__ == '__main__': main()
