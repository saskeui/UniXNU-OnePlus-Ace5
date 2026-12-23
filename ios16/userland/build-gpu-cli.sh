#!/bin/sh
# Explicitly invoked only; profile generation never executes this script.
# Builds the standalone /var/jb proof-of-concept GiuliaGPU userspace client.
set -eu
if [ "$#" -ne 1 ]; then echo "usage: $0 NEW_OUTPUT_DIRECTORY (macOS + iPhoneOS SDK)" >&2; exit 2; fi
mkdir "$1"
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=16.0 -std=c11 -O2 \
  -Wall -Wextra -Werror -I "$here/../gpu" "$here/giulia-gpu-cli.c" \
  -framework IOKit -framework CoreFoundation -o "$1/giulia-gpu-cli"
codesign --force --sign - "$1/giulia-gpu-cli"
codesign --verify --strict "$1/giulia-gpu-cli"
