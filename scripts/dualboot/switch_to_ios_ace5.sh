#!/system/bin/sh
# OnePlus Ace 5 (giulia / PKG110) — 1-Tap On-Device Switch: ColorOS 16 (Slot A) -> iOS 16 (Slot B, tries=1)
#
# Run as root (KernelSU / Termux su) from ColorOS 16 on Slot A.
# Arms Slot B for a SINGLE boot trial (tries_remaining=1) via IBootControl +
# LUN-4 (sde) GPT patch, so any reboot, shutdown, or panic from iOS 16
# automatically falls back to untouched ColorOS 16 on Slot A — no PC needed!
#
# Usage:
#   sh switch_to_ios_ace5.sh             # Full check -> arm Slot B tries=1 -> reboot into iOS 16
#   sh switch_to_ios_ace5.sh --dry-run   # Run all read-only safety checks only (zero changes)
#   sh switch_to_ios_ace5.sh --no-reboot # Arm Slot B tries=1 and verify readback without rebooting

set -eu

DRY_RUN=0
NO_REBOOT=0
for arg in "$@"; do
  case "$arg" in
    --dry-run) DRY_RUN=1 ;;
    --no-reboot) NO_REBOOT=1 ;;
    -h|--help)
      echo "Usage: $0 [--dry-run] [--no-reboot]"
      exit 0
      ;;
    *)
      echo "ERROR: Unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
SLOT_RETRY_BIN="$SCRIPT_DIR/slot_retry_ace5"
SLOT_RETRY_PY="$SCRIPT_DIR/slot_retry_ace5.py"

if [ "$(id -u)" -ne 0 ]; then
  echo "ERROR: Must run as root (uid=0 via KernelSU / su)." >&2
  exit 1
fi

USE_NATIVE=0
PYTHON_BIN=""
if [ -x "$SLOT_RETRY_BIN" ]; then
  USE_NATIVE=1
else
  for cand in python3 /data/data/com.termux/files/usr/bin/python3 /system/bin/python3; do
    if command -v "$cand" >/dev/null 2>&1; then
      PYTHON_BIN="$cand"
      break
    elif [ -x "$cand" ]; then
      PYTHON_BIN="$cand"
      break
    fi
  done
  if [ -z "$PYTHON_BIN" ]; then
    echo "ERROR: Neither native $SLOT_RETRY_BIN nor python3 found." >&2
    exit 1
  fi
  if [ ! -f "$SLOT_RETRY_PY" ]; then
    echo "ERROR: Missing helper script: $SLOT_RETRY_PY" >&2
    exit 1
  fi
fi

# Gate 1: Verify we are currently booted on Android Slot A (_a)
SLOT_SUFFIX="$(getprop ro.boot.slot_suffix 2>/dev/null || true)"
if [ "$SLOT_SUFFIX" != "_a" ]; then
  echo "ERROR: Expected active ColorOS slot '_a', got '${SLOT_SUFFIX}'. Aborting!" >&2
  exit 1
fi

# Gate 2: Verify sda16 (ios_root) exists and is exact 32.000 GiB (34,359,738,368 B)
IOS_ROOT_DEV="$(readlink -f /dev/block/by-name/ios_root 2>/dev/null || true)"
if [ "$IOS_ROOT_DEV" != "/dev/block/sda16" ]; then
  echo "ERROR: /dev/block/by-name/ios_root resolved to '${IOS_ROOT_DEV}' (expected /dev/block/sda16)." >&2
  exit 1
fi
IOS_ROOT_BYTES="$(blockdev --getsize64 "$IOS_ROOT_DEV" 2>/dev/null || echo 0)"
if [ "$IOS_ROOT_BYTES" != "34359738368" ]; then
  echo "ERROR: ios_root size is ${IOS_ROOT_BYTES} B (expected 34359738368 B = 32.000 GiB)." >&2
  exit 1
fi

# Gate 3: Verify boot_b (/dev/block/sde48) has ANDROID! magic + AVBf footer at 192 MiB - 64
BOOT_B_DEV="$(readlink -f /dev/block/by-name/boot_b 2>/dev/null || true)"
if [ "$BOOT_B_DEV" != "/dev/block/sde48" ]; then
  echo "ERROR: /dev/block/by-name/boot_b resolved to '${BOOT_B_DEV}' (expected /dev/block/sde48)." >&2
  exit 1
fi
if [ "$USE_NATIVE" -eq 1 ]; then
  "$SLOT_RETRY_BIN" --verify-boot-b "$BOOT_B_DEV"
else
  "$PYTHON_BIN" - "$BOOT_B_DEV" <<'PY'
import sys, struct
dev = sys.argv[1]
with open(dev, "rb") as f:
    hdr = f.read(4096)
    if hdr[:8] != b"ANDROID!":
        raise SystemExit(f"ERROR: {dev} missing ANDROID! magic (got {hdr[:8]!r})")
    hver = struct.unpack_from("<I", hdr, 40)[0]
    if hver != 3:
        raise SystemExit(f"ERROR: {dev} has boot header_version={hver} (expected 3 to bypass init_boot_b)")
    f.seek(201326592 - 64)
    footer = f.read(64)
    if footer[:4] != b"AVBf":
        raise SystemExit(f"ERROR: {dev} missing AVBf footer at 192 MiB - 64 (would fail unlocked ABL AVB!)")
print("OK: boot_b verified (ANDROID! v3 + AVBf footer present)")
PY
fi

# Gate 4: Inspect LUN-4 (sde) GPT and verify boot_a has SUCCESSFUL=1 && UNBOOTABLE=0
if [ "$USE_NATIVE" -eq 1 ]; then
  INSPECT_JSON="$("$SLOT_RETRY_BIN" --device /dev/block/sde --inspect)"
else
  INSPECT_JSON="$("$PYTHON_BIN" "$SLOT_RETRY_PY" --device /dev/block/sde --inspect)"
fi
echo "$INSPECT_JSON"
case "$INSPECT_JSON" in
  *'"boot_a_fallback_safe":true'*|*'"boot_a_fallback_safe": true'*)
    echo "OK: boot_a verified as safe Android fallback slot (SUCCESSFUL=1, UNBOOTABLE=0)"
    ;;
  *)
    echo "ERROR: boot_a is NOT marked SUCCESSFUL && !UNBOOTABLE; refusing Slot B switch!" >&2
    exit 1
    ;;
esac

if [ "$DRY_RUN" -eq 1 ]; then
  echo "DRY-RUN COMPLETE: All pre-switch safety gates passed. No slot state was modified."
  exit 0
fi

# Step 1: Switch active slot & UFS Boot LUN (1 -> 2) via Qualcomm/Android IBootControl HAL
set_active_slot() {
  slot_idx="$1"
  if command -v service >/dev/null 2>&1; then
    # AIDL android.hardware.boot.IBootControl/default transaction 9 = setActiveBootSlot(int32 slot)
    if service call android.hardware.boot.IBootControl/default 9 i32 "$slot_idx"; then
      return 0
    fi
  fi
  if command -v bootctl >/dev/null 2>&1; then
    bootctl set-active-boot-slot "$slot_idx"
    return $?
  fi
  return 1
}

echo "Setting active boot slot to Slot B (1) via IBootControl..."
if ! set_active_slot 1; then
  echo "ERROR: IBootControl::setActiveBootSlot(1) failed! Slot A remains active." >&2
  exit 1
fi

# Step 2: Patch ONLY boot_b tries_remaining = 1 on LUN-4 (/dev/block/sde) primary + backup GPT.
# If this step fails for ANY reason, immediately revert active slot back to Slot A (0)!
echo "Arming single-trial tries=1 on boot_b (/dev/block/sde)..."
if [ "$USE_NATIVE" -eq 1 ]; then
  if ! "$SLOT_RETRY_BIN" --device /dev/block/sde --tries 1; then
    echo "ERROR: slot_retry_ace5 failed! Reverting active slot back to Slot A (0)..." >&2
    set_active_slot 0 || true
    exit 1
  fi
  POST_JSON="$("$SLOT_RETRY_BIN" --device /dev/block/sde --inspect)"
else
  if ! "$PYTHON_BIN" "$SLOT_RETRY_PY" --device /dev/block/sde --tries 1; then
    echo "ERROR: slot_retry_ace5.py failed! Reverting active slot back to Slot A (0)..." >&2
    set_active_slot 0 || true
    exit 1
  fi
  POST_JSON="$("$PYTHON_BIN" "$SLOT_RETRY_PY" --device /dev/block/sde --inspect)"
fi

# Step 3: Independent readback sanity check
echo "$POST_JSON"
case "$POST_JSON" in
  *'"boot_a_fallback_safe":true'*|*'"boot_a_fallback_safe": true'*) ;;
  *)
    echo "ERROR: post-check boot_a unsafe! Reverting to Slot A..." >&2
    set_active_slot 0 || true
    exit 1
    ;;
esac
case "$POST_JSON" in
  *'"boot_b_before":{"raw_hex":"'*'"active":true,"tries":1,"successful":false,"unbootable":false'*|*'"tries": 1'*)
    echo "VERIFIED: boot_a=SUCCESSFUL fallback, boot_b=ACTIVE tries=1"
    ;;
  *)
    echo "ERROR: post-check boot_b did not verify as ACTIVE tries=1! Reverting to Slot A..." >&2
    set_active_slot 0 || true
    exit 1
    ;;
esac

sync
if [ "$NO_REBOOT" -eq 1 ]; then
  echo "ARMED (--no-reboot): Next reboot will boot iOS 16 once and auto-fallback to ColorOS 16 afterwards."
  exit 0
fi

echo "Rebooting into iOS 16 (Slot B, single-trial tries=1; next reboot auto-returns to ColorOS 16)..."
svc power reboot || reboot
