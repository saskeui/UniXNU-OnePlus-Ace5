#!/bin/sh
# Explicitly invoked only; profile generation never executes this script.
# Builds the standalone /var/jb/usr/local/lib/libgiulia-gpu.dylib Adreno 750v2 library.
set -eu
if [ "$#" -ne 1 ]; then echo "usage: $0 NEW_OUTPUT_DIRECTORY (macOS + iPhoneOS SDK)" >&2; exit 2; fi
mkdir "$1"
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=16.0 -std=c11 -O2 \
  -dynamiclib -install_name /var/jb/usr/local/lib/libgiulia-gpu.dylib \
  -Wall -Wextra -Werror -I"$here/../gpu" "$here/libgiulia-gpu.c" \
  -framework IOKit -framework CoreFoundation -o "$1/libgiulia-gpu.dylib"
codesign --force --sign - "$1/libgiulia-gpu.dylib"
codesign --verify --strict "$1/libgiulia-gpu.dylib"
