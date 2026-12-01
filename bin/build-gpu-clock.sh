#!/data/data/com.termux/files/usr/bin/bash
set -euo pipefail
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
PKG="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="${ANDROID_HW_BRIDGE:-$PREFIX/tmp/android-hw-bridge}"
DD_SRC="${DROIDDECK_SRC:-$HOME/DroidDeck-gpu-clock}"

command -v clang >/dev/null 2>&1 || { echo 'clang missing: pkg install clang'; exit 1; }
command -v git >/dev/null 2>&1 || { echo 'git missing: pkg install git'; exit 1; }

if [ ! -f "$DD_SRC/app/src/main/cpp/gpuclock/kgsl_clock.c" ] || \
   [ ! -f "$DD_SRC/app/src/main/cpp/adrenotools/src/hook/kgsl.h" ]; then
  rm -rf "$ROOT/build/DroidDeck"
  mkdir -p "$ROOT/build"
  git clone --depth 1 --filter=blob:none --sparse \
    https://github.com/Droid-Deck/DroidDeck.git "$ROOT/build/DroidDeck"
  DD_SRC="$ROOT/build/DroidDeck"
  git -C "$DD_SRC" sparse-checkout set \
    app/src/main/cpp/gpuclock \
    app/src/main/cpp/adrenotools/src/hook
fi

mkdir -p "$ROOT/bin"
clang -O2 -Wall -Wextra -Wno-unused-parameter \
  -I "$DD_SRC" "$PKG/src/gpu_clock_probe.c" \
  -o "$ROOT/bin/gpu-clock-probe"
chmod 0755 "$ROOT/bin/gpu-clock-probe"
echo "Built KGSL hardware-counter sampler: $ROOT/bin/gpu-clock-probe"
