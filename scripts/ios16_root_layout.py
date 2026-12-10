"""Create required directories in a new iOS root without skipping migration.

Only for freshly assembled images. No Setup, account, activation, migration
completion, or system-binary changes are made here.
"""
import os
from pathlib import Path
import plistlib

VERSION = '/System/Library/CoreServices/SystemVersion.plist'
MIGRATION = '/private/var/mobile/Library/Preferences/com.apple.migration.plist'
DIRECTORIES = (
    ('/private/var/containers', 0), ('/private/var/containers/Bundle', 33),
    ('/private/var/containers/Data', 0), ('/private/var/containers/Data/System', 0),
    ('/private/var/containers/Shared', 0),
    ('/private/var/containers/Shared/SystemGroup', 0),
    ('/private/var/containers/Temp', 0),
)


class MountedRoot:
    def __init__(self, root):
        self.root = Path(root).resolve(strict=True)

    def path(self, name):
        path = self.root / name.lstrip('/')
        if not path.resolve().is_relative_to(self.root):
            raise ValueError('Path escapes the new root')
        if any(p.is_symlink() for p in (path, *path.parents) if p != self.root):
            raise ValueError('Symlink in root layout path')
        return path

    def _leaf_path(self, name):
        rel = name.lstrip('/')
        if not rel:
            raise ValueError('Empty root path')
        parts = Path(rel).parts
        if any(part in ('', '.', '..') for part in parts):
            raise ValueError(f'Unsafe root path: {name}')
        parent = self.root.joinpath(*parts[:-1]) if len(parts) > 1 else self.root
        if not parent.resolve().is_relative_to(self.root):
            raise ValueError('Path escapes the new root')
        if any(p.is_symlink() for p in (parent, *parent.parents) if p != self.root):
            raise ValueError('Symlink in root layout parent path')
        return parent / parts[-1]

    def exists(self, name):
        return self.path(name).exists()

    def is_symlink(self, name):
        return self._leaf_path(name).is_symlink()

    def readlink(self, name):
        return os.readlink(self._leaf_path(name))

    def read(self, name):
        return self.path(name).read_bytes()

    def directory(self, name, uid, mode=0o755):
        path = self.path(name)
        if path.exists():
            if not path.is_dir():
                raise ValueError(f'Expected directory: {name}')
            return
        path.mkdir()
        if hasattr(os, 'chown'):
            os.chown(path, uid, uid)
        os.chmod(path, mode)

    def write(self, name, data, uid=0, mode=0o644):
        path = self.path(name)
        path.write_bytes(data)
        if hasattr(os, 'chown'):
            os.chown(path, uid, uid)
        os.chmod(path, mode)

    def symlink(self, target, link_name, uid=0):
        path = self._leaf_path(link_name)
        if path.is_symlink():
            if os.readlink(path) == target:
                return
            raise ValueError(f'Symlink target mismatch at {link_name}')
        if path.exists():
            raise ValueError(f'Symlink destination already exists: {link_name}')
        os.symlink(target, path)
        if hasattr(os, 'lchown'):
            os.lchown(path, uid, uid)

    def move(self, source, destination):
        if self.exists(destination): raise ValueError('Move destination exists')
        self.path(source).rename(self.path(destination))


class GuestRoot:
    def __init__(self, guest):
        self.guest = guest

    def exists(self, name):
        return self.guest.exists(name)

    def is_symlink(self, name):
        return bool(self.guest.is_symlink(name))

    def readlink(self, name):
        return self.guest.readlink(name)

    def read(self, name):
        return self.guest.read_file(name)

    def directory(self, name, uid, mode=0o755):
        if self.exists(name):
            if not self.guest.is_dir(name, followsymlinks=False):
                raise ValueError(f'Expected directory: {name}')
            return
        self.guest.mkdir(name)
        self.guest.chown(uid, uid, name)
        self.guest.chmod(mode, name)

    def write(self, name, data, uid=0, mode=0o644):
        if self.guest.is_symlink(name): raise ValueError('Symlink write target')
        self.guest.write(name, data)
        self.guest.chown(uid, uid, name)
        self.guest.chmod(mode, name)

    def symlink(self, target, link_name, uid=0):
        if self.guest.is_symlink(link_name):
            if self.guest.readlink(link_name) == target:
                return
            raise ValueError(f'Symlink target mismatch at {link_name}')
        if self.exists(link_name):
            raise ValueError(f'Symlink destination already exists: {link_name}')
        self.guest.ln_s(target, link_name)
        self.guest.lchown(uid, uid, link_name)

    def move(self, source, destination):
        if self.exists(destination): raise ValueError('Move destination exists')
        self.guest.mv(source, destination)


def prepare_layout(root, build):
    if plistlib.loads(root.read(VERSION))['ProductBuildVersion'] != build:
        raise ValueError('System build does not match the verified source')
    if root.exists(MIGRATION) or root.exists('/private/var/datamigrator/migrate'):
        raise ValueError('Expected a fresh image with no migration history')
    for name, uid in DIRECTORIES:
        root.directory(name, uid)
    if root.exists(MIGRATION):
        raise ValueError('Migration completion override must remain absent')
    return {'build': build, 'migration_completion_seeded': False,
            'normal_migration_enabled': True,
            'container_directories': [name for name, _ in DIRECTORIES],
            'scope': 'container directories only; normal first-boot migration',
            'hardware_verified': False}
