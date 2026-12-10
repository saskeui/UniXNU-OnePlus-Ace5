#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
test_dir="$(mktemp -d -t giulia-audio-tests.XXXXXXXX)"
trap 'rm -f "$test_dir"/*; rmdir "$test_dir"' EXIT
python3 scripts/check-audio-mapping.py
for name in mapping terminal boot transport power scm native graph sia9177 spf_playback adsp_pas; do
  clang -std=c11 -Wall -Wextra -Werror -Wshorten-64-to-32 -fsanitize=address,undefined -fno-sanitize-recover=all \
    "tests/ios16_audio_${name}.c" -o "$test_dir/$name"
  "$test_dir/$name"
done
# The same immutable mapping, SIA9177, and ADSP PAS headers must also be usable by IOKit C++ code.
clang++ -x c++ -std=c++14 -Wall -Wextra -Werror -c tests/ios16_audio_mapping.c -o "$test_dir/mapping.o"
clang++ -x c++ -std=c++14 -Wall -Wextra -Werror -c tests/ios16_audio_sia9177.c -o "$test_dir/sia9177.o"
clang++ -x c++ -std=c++14 -Wall -Wextra -Werror -Wshorten-64-to-32 -c tests/ios16_audio_spf_playback.c -o "$test_dir/spf_playback.o"
clang++ -x c++ -std=c++14 -Wall -Wextra -Werror -Wshorten-64-to-32 -c tests/ios16_audio_adsp_pas.c -o "$test_dir/adsp_pas.o"
python3 -m unittest discover -s tests -p 'test_audio*.py' -v
