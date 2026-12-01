#!/bin/bash
set -euo pipefail
ROOT="${ANDROID_HW_BRIDGE:-/tmp/android-hw-bridge}"
SRC="$ROOT/src/libandroidhw.c"; OUT="$ROOT/libandroidhw.so"
command -v gcc >/dev/null || { echo 'Install gcc: apt update && apt install -y build-essential'; exit 1; }
gcc -O2 -Wall -Wextra -Wno-nonnull-compare -fPIC -shared -Wl,-z,relro -o "$OUT" "$SRC" -ldl
chmod 755 "$OUT"
echo "Built $OUT"
echo "Test: ANDROID_HW_BRIDGE=$ROOT LD_PRELOAD=$OUT cat /proc/stat"
