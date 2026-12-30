#!/usr/bin/env bash
# Builds the desktop launcher host and runs every launcher test: the UI and
# library suite, the artwork downloader (canned replies, no network), the
# cover cache and the title music finder. Usage: test-native-launcher.sh WORK_DIR
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${1:?usage: test-native-launcher.sh WORK_DIR}"
mkdir -p "$WORK"
WORK="$(cd "$WORK" && pwd)"
"$ROOT/scripts/build-native-launcher.sh" "$WORK/hardrpg-native"
LIBS="$(pkg-config --cflags --libs libpng libturbojpeg libwebp)"
"${CXX:-c++}" -std=c++14 -O2 -I"$ROOT/src" "$ROOT/tests/art-fetch.cpp" "$ROOT/src/native_launcher/art_fetch.cpp" \
    "$ROOT/src/native_launcher/image.cpp" $LIBS $(pkg-config --cflags --libs libcurl) -pthread -o "$WORK/art-fetch-tests"
"${CXX:-c++}" -std=c++14 -O2 -I"$ROOT/src" "$ROOT/tests/art-loader.cpp" "$ROOT/src/native_launcher/art_loader.cpp" \
    "$ROOT/src/native_launcher/image.cpp" $LIBS -pthread -o "$WORK/art-loader-tests"
"${CXX:-c++}" -std=c++14 -O2 -I"$ROOT/src" "$ROOT/tests/theme.cpp" "$ROOT/src/native_launcher/theme.cpp" \
    $(pkg-config --cflags --libs physfs) -o "$WORK/theme-tests"
"${CXX:-c++}" -std=c++14 -O2 -I"$ROOT/src" "$ROOT/tests/hero-fade.cpp" -o "$WORK/hero-fade-tests"
"${CXX:-c++}" -std=c++14 -O2 -I"$ROOT/src" "$ROOT/tests/tilt.cpp" -o "$WORK/tilt-tests"
# Installed copies of 0.7.5 decide with their own code whether this is an update.
"${CXX:-c++}" -std=c++14 -O2 -DUPDATE_CHECK='"native_launcher/update_check.h"' -I"$ROOT/src" "$ROOT/tests/update-path.cpp" -o "$WORK/update-path-tests"
"$WORK/update-path-tests"
if git -C "$ROOT" cat-file -e 295366e1:src/native_launcher/update_check.h 2>/dev/null; then
    git -C "$ROOT" show 295366e1:src/native_launcher/update_check.h > "$WORK/update_check_075.h"
    "${CXX:-c++}" -std=c++14 -O2 -DUPDATE_CHECK='"update_check_075.h"' -I"$WORK" -I"$ROOT/src" "$ROOT/tests/update-path.cpp" -o "$WORK/update-path-075-tests"
    "$WORK/update-path-075-tests"
else
    echo "update path from 0.7.5: skipped, its commit is not in this checkout"
fi
for suite in art-fetch art-loader theme hero-fade tilt; do
    rm -rf "$WORK/$suite" && mkdir -p "$WORK/$suite"
    "$WORK/$suite-tests" "$WORK/$suite"
done
python3 "$ROOT/tests/native-launcher.py" "$WORK/hardrpg-native" "$WORK"
