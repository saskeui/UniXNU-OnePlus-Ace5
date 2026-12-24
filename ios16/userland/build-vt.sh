#!/bin/sh
# Explicitly invoked only; profile generation never executes this script.
# Builds the standalone /var/jb/usr/local/lib/libgiulia-vt.dylib hardware video library.
set -eu
if [ "$#" -ne 1 ]; then echo "usage: $0 NEW_OUTPUT_DIRECTORY (macOS + iPhoneOS SDK)" >&2; exit 2; fi
mkdir "$1"
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=16.0 -std=c11 -O2 \
  -dynamiclib -install_name /var/jb/usr/local/lib/libgiulia-vt.dylib \
  -Wall -Wextra -Werror -I"$here/../media" "$here/libgiulia-vt.c" \
  -framework IOKit -framework CoreFoundation -o "$1/libgiulia-vt.dylib"
codesign --force --sign - "$1/libgiulia-vt.dylib"
codesign --verify --strict "$1/libgiulia-vt.dylib"
