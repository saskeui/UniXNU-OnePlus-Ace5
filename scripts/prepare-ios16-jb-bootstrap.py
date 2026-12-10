"""Validate a local open-source ARM64 rootless /var/jb bootstrap and export its CDHash manifest.

Reads a user-supplied local directory or tar archive (.tar/.tar.gz/.tgz/.tar.xz),
verifies every Mach-O is a signed iOS ARM64 executable/dylib/bundle (rejecting
unsigned binaries, arm64e, macOS binaries, and unsafe path/symlink traversals),
and writes a schema-1 jb-trust-manifest.json for make-ios16-trust-catalog.py.

Never modifies any device, disk image, or system directory.
"""
import argparse
import json
from pathlib import Path

from ios16_jb_rootfs import build_jb_manifest, inspect_jb_bootstrap


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        '--source', type=Path, required=True,
        help='Local directory or tar archive containing open-source ARM64 /var/jb tools',
    )
    parser.add_argument(
        '--manifest', type=Path, required=True,
        help='Output path for the generated jb-trust-manifest.json',
    )
    parser.add_argument(
        '--overwrite', action='store_true',
        help='Allow replacing an existing manifest output file',
    )
    args = parser.parse_args()
    if args.manifest.exists() and not args.overwrite:
        parser.error('Use a new --manifest path or pass --overwrite')

    plan = inspect_jb_bootstrap(args.source)
    manifest = build_jb_manifest(
        plan['macho_inventory'],
        der_only_warnings=plan['der_only_entitlement_warnings'],
    )
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    summary = {
        'source': plan['source'],
        'manifest': str(args.manifest.resolve()),
        'files_checked': len(plan['files']),
        'symlinks_checked': len(plan['symlinks']),
        'macho_binaries': len(plan['macho_inventory']),
        'unique_cdhashes': manifest['unique_cdhashes'],
        'der_only_entitlement_warnings': manifest['der_only_entitlement_warnings'],
        'total_bytes': plan['total_bytes'],
    }
    print(json.dumps(summary, indent=2))


if __name__ == '__main__':
    main()
