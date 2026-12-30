#!/usr/bin/env bash
# Builds the pinned Ruby with deps/ruby-vita-a2d396e-clean.patch for the host and checks the
# eval cache: tests/eval-cache.rb must print the same with RUBY_EVAL_CACHE=0 and =1. Also checks the
# instance variable cache of sprites and other engine objects, and the compiled helper scripts.
#   scripts/test-eval-cache-host.sh <empty work dir>
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WS=$(mkdir -p "$1" && cd "$1" && pwd)
SRC="$WS/ruby"
if [[ ! -x "$WS/build/ruby" ]]; then
    rm -rf "$SRC" "$WS/build"
    mkdir -p "$SRC" "$WS/build"
    tar --zstd -xf "$ROOT/deps/vendor/ruby-vita-a2d396e-tree.tar.zst" -C "$SRC"
    (cd "$SRC" && patch -p1 -s < "$ROOT/deps/ruby-vita-a2d396e-clean.patch" && ./autogen.sh >/dev/null)
    # The build runs generators with the system Ruby, which may lack the erb gem: use the tree's.
    mkdir -p "$WS/erblib" && cp -r "$SRC/lib/erb.rb" "$SRC/lib/erb" "$WS/erblib/"
    printf '#!/bin/sh\nexec ruby -I%s "$@"\n' "$WS/erblib" > "$WS/baseruby" && chmod +x "$WS/baseruby"
    (cd "$WS/build" && "$SRC/configure" --disable-install-doc --disable-jit-support --with-baseruby="$WS/baseruby" \
        --with-out-ext=openssl,psych,fiddle,readline,dbm,gdbm,ripper \
        CFLAGS="-O2 -std=gnu99 -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration" \
        >/dev/null && make -j"$(nproc)" ruby >/dev/null)
fi
R=("$WS/build/ruby" --disable-gems -I "$SRC/lib" -I "$WS/build")
RUBY_EVAL_CACHE=0 "${R[@]}" "$ROOT/tests/eval-cache.rb" > "$WS/off.out"
RUBY_EVAL_CACHE=1 "${R[@]}" "$ROOT/tests/eval-cache.rb" > "$WS/on.out"
diff -u "$WS/off.out" "$WS/on.out"
echo "eval cache: same output with the cache off and on ($(wc -l < "$WS/on.out") checks)"
"${R[@]}" "$ROOT/tests/preload-cache.rb"
for seed in 1 2 3; do SEED=$seed COMPACT=1 STRESS=1 "${R[@]}" "$ROOT/tests/generic-ivar-cache.rb"; done
RUBY_GENIV_CACHE=0 SEED=1 COMPACT=1 STRESS=1 "${R[@]}" "$ROOT/tests/generic-ivar-cache.rb" # rgss-off.txt: ivar-cache
