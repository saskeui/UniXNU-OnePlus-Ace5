# iOS 16.7.16 (20H392) Rootless `/var/jb`, Files.app HFSX & CJK Rootfs Guide

This document summarizes the rootfs audit and opt-in build flags for OnePlus Ace 5 (`giulia`, SM8650) running Darwin 22.6.0 / iOS 16.7.16 (`20H392`) on a standalone HFSX+Journal root volume (`sda16 ios_root`).

All functionality documented here is strictly scoped to legitimate open-source developer tooling, local storage compatibility, and localization. No activation, account, or DRM code is modified.

## 1. `Files.app` & System Share Sheet HFSX Compatibility (`--files-compat`)

### Audited `20H392` Findings
Read-only inspection of the verified `20H392` HFSX base image and Ace 5 kernel patches established:
- **Missing local storage directories**: Base `20H392` only contains `.forward`, `Applications`, `Library`, and `Media` under `/private/var/mobile`. Directories referenced by `Files.app`, `fileproviderd`, `LocalStorageFileProvider.appex`, and `containermanagerd` (`/private/var/mobile/Documents`, `/private/var/mobile/Library/Mobile Documents`, `/private/var/mobile/Library/Application Support/FileProvider`, `/private/var/mobile/Library/CloudStorage`, `/private/var/mobile/Library/LiveFiles`, `/private/var/mobile/Containers/...`) are absent prior to first-boot creation.
- **APFS-only FeatureFlags & daemon jobs**: `20H392` ships enabled APFS-specific flags in `/System/Library/FeatureFlags/Domain/`:
  - `GenerationalStorage.plist`: `ApfsDocID = True`
  - `FileProvider.plist`: `DirectoryEviction`, `EvictUsingPurgeSingleFile`, `PackageEviction`, `PeriodicFPCK = True`
  - `iCloudDrive.plist`: `requestCKCacheAssetClone = True`
  - `launchd.plist`: `com.apple.filesystems.apfs_iosd` maintenance activities.
- **Daemon survival & Jetsam headroom**: Neither `--startup-compat` nor `--perf-compat` prunes or throttles `com.apple.FileProvider`, `com.apple.FileCoordination`, `com.apple.fseventsd`, `com.apple.sharingd`, `com.apple.pasteboard.pasted`, `com.apple.quicklook.ThumbnailsAgent`, or `com.apple.pluginkit.pkd`. Stock D22 Jetsam limits for `com.apple.FileProvider` (12 MiB) and `com.apple.fseventsd` (8 MiB) are tight for 4-6 GiB RAM builds.
- **Staged system app note**: `Files.app` (`com.apple.DocumentsApp`) resides at `/private/var/staged_system_apps/Files.app` (with placeholder in `/System/Library/AppPlaceholders/Files.app`) as part of the 32 trust-audited staged apps and is left untouched.
- **Kernel sandbox boundary note (documented limitation)**: The current permissive sandbox stand-in (`0050-sweet-sandbox-policy.patch`) returns `ENOENT` for `__mac_syscall("Sandbox", 5)` (extension issue) and `6` (extension consume). Cross-process `FPSandboxingURLWrapper` bookmark handoffs between `Files.app`, `fileproviderd`, and Share Sheet extensions (`SaveToFiles.appex`, `com.apple.UIKit.ShareUI.appex`) remain bounded by that kernel policy until kernel-side extension tokens are implemented separately.

### What `--files-compat` Applies
- Creates the mobile local storage, FileProvider, and container directories (`501:501`, `0755`).
- Merges non-destructive HFSX preferences (`501:501`, `0600`):
  - `com.apple.DocumentsApp.plist`: `ShowFilenameExtensionsKey = True`, `UseDSEnumForLocalStorage = False`
  - `com.apple.FileProvider.plist`: `FPICloudDriveOnFPFSEnabled = False`
  - `com.apple.FileProvider.LocalStorage.plist`: `showsAppContainers = True`
- Writes non-destructive FeatureFlags overrides under `/private/var/preferences/FeatureFlags/Domain/` (reached via `/Library/Preferences -> ../private/var/preferences`, `0:0`, `0644`, XML plist) disabling `ApfsDocID`, APFS dataless eviction/FPCK flags, and `requestCKCacheAssetClone`.
- Verifies all 7 required Files/ShareSheet daemons exist and are enabled in `/System/Library/xpc/launchd.plist`, throttles APFS-only `com.apple.filesystems.apfs_iosd`, and raises D22/D221 Jetsam soft/hard limits for `FileProvider` (48/32 MiB), `fseventsd` (24/16 MiB), `sharingd` (64/48 MiB), and `pkd` (32/24 MiB).

## 2. Open-Source `/var/jb` Rootless Environment (`--jb-rootless`)

### Architecture & `GiuliaAMFI` Trust-Cache Flow
1. **Kernel exec (`sweet_amfi`)**: `0035`/`0036` marks any validly code-signed Mach-O on `MNT_ROOTFS` with `CS_SIGNED | CS_PLATFORM_BINARY` and parses **XML** embedded entitlements (`CSMAGIC_EMBEDDED_ENTITLEMENTS`, `0xfade7171`) into `SweetEntitlements`. DER-only entitlements (`0xfade7172`) are ignored by `SweetEntitlements`, so ad-hoc signed tools requiring entitlements should embed XML entitlements (e.g., via `ldid -S<ent.xml>` or `codesign --entitlements`).
2. **User-space AMFI query (`GiuliaAMFI.cpp`)**: `AppleMobileFileIntegrity` selector 6 serves exact 20-byte CodeDirectory hash membership queries from DarwinBoot's `kernel.macho.trustcache` bundle (up to 128 Apple v2 trust-cache modules validated by `giulia_trust_catalog.h`).
3. **Zero-kernel-rebuild registration**:
   - `rebuild-ios16-userdata.py --jb-rootless [DIR_OR_TAR]` stages the rootless FHS scaffold under `/private/var/jb` (resolved through stock `/var -> private/var` symlink without creating a symlink loop), writes `/private/var/jb/etc/profile`, `/private/var/jb/etc/jb-boot.sh`, and `/Library/LaunchDaemons/org.giulia.jb-boot.plist`, and exports `jb-trust-manifest.json`.
   - When invoked with no bootstrap path (or no signed ARM64 shell/`jb-boot` binary), `org.giulia.jb-boot.plist` stays `Disabled = True` and `RunAtLoad = False` as a safe no-op.
   - When invoked with a user-supplied open-source ARM64 bootstrap directory or tar archive (e.g., Procursus `bash`/`zsh`/`coreutils`/`dropbear`/`openssh`), every Mach-O is preflight-validated (ARM64 iOS/simulator only; `arm64e`, macOS, and unsigned binaries rejected), `org.giulia.jb-boot.plist` is enabled and registered in `/System/Library/xpc/launchd.plist`, and if `dropbear` or `sshd` is present, an opt-in disabled SSH config template (`/var/jb/etc/jb-ssh.conf` + `/var/jb/Library/LaunchDaemons/org.giulia.jb-ssh.plist`) is staged for `en0` (Wi-Fi) / `en1` (USB-NCM).
   - Pass the exported `jb-trust-manifest.json` to `make-ios16-trust-catalog.py --jb-manifest` to append a 4th Apple v2 trust-cache module (`GiuliaRootlessJBTrustCache`) directly into `kernel.macho.trustcache`.

### Example Workflow (Offline Host)
```sh
# 1. Optional standalone preflight of an open-source ARM64 rootless tarball:
python3 scripts/prepare-ios16-jb-bootstrap.py \
  --source /path/to/procursus-arm64.tar.gz \
  --manifest /path/to/jb-trust-manifest.json

# 2. Rebuild HFSX rootfs with Files.app compat + /var/jb rootless + zh-CN:
sudo python3 scripts/rebuild-ios16-userdata.py \
  --source /path/to/base-20H392.img \
  --report /path/to/root-for-rebuild.json \
  --out /path/to/out-wave4b \
  --startup-compat --migration-baseline --skip-setup \
  --perf-compat --zh-cn --files-compat \
  --jb-rootless /path/to/procursus-arm64.tar.gz \
  --target-partition ios_root

# 3. Rebuild kernel.macho.trustcache with the 4th v2 module for /var/jb binaries:
python3 scripts/make-ios16-trust-catalog.py \
  --ipsw /path/to/iPhone10,3,iPhone10,6_16.7.16_20H392_Restore.ipsw \
  --root /path/to/out-wave4b/giulia-ios16-userdata.img \
  --root-report /path/to/out-wave4b/root.json \
  --jb-manifest /path/to/out-wave4b/jb-trust-manifest.json \
  --out /path/to/out-wave4b-trust
```

## 3. Simplified Chinese CJK Fonts & Input Assets Audit (`20H392`)

Read-only inspection of `20H392` confirmed all required CJK fonts and Pinyin assets are already present in stock firmware (no additional font copying or cache bloating required):
- `/System/Library/Fonts/LanguageSupport/PingFang.ttc` (74.26 MiB; primary SC/TC/HK UI font; Apple replaced standalone `STHeiti` with PingFang SC aliases in CoreText since iOS 9)
- `/System/Library/Fonts/Core/HiraginoKakuGothic.ttc` (22.61 MiB), `CoreUI/HiraginoMaruGothProN.ttc` (9.27 MiB), `AppFonts/HiraginoMincho.ttc` (18.46 MiB), `Core/AppleSDGothicNeo.ttc` (21.22 MiB)
- `/System/Library/Fonts/CoreAddition/AppleColorEmoji-160px.ttc` (130.38 MiB)
- `/System/Library/TextInput/TextInput_zh.bundle` (`InputMode_zh.plist`, `Keyboard-zh_Hans-Pinyin.plist`, Shuangpin, Wubihua, Wubixing, HWR) matching `--zh-cn`'s `zh_Hans-Pinyin@sw=Pinyin-Simplified;hw=Automatic`
- `/System/Library/LinguisticData/RequiredAssets_zh-Hans.bundle/AssetData/` (`sys.dic`, `supplement.dic`, `lexicon.dat`, `ctc.dat`, `Chinese.lm`, `syllablenew.lm`)
- `zh_CN.lproj` present in `SpringBoard.app`, `Preferences.app`, and `Files.app`.
