#!/data/data/com.termux/files/usr/bin/bash
set -euo pipefail
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
PKG="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="$PREFIX/tmp/android-hw-bridge"
mkdir -p "$ROOT"
[ -x "$ROOT/bin/collector.sh" ] && bash "$ROOT/bin/collector.sh" stop >/dev/null 2>&1 || true
cp -a "$PKG/src" "$PKG/bin" "$ROOT/"
chmod +x "$ROOT/bin/collector.sh" "$ROOT/bin/build-in-ubuntu.sh" "$ROOT/bin/build-gpu-clock.sh" "$ROOT/bin/install-termux.sh" "$ROOT/bin/android-hw"
if ! command -v clang >/dev/null 2>&1; then echo 'clang missing. Install with: pkg install clang'; exit 1; fi
clang -O2 -Wall -Wextra -o "$ROOT/bin/host-sampler" "$ROOT/src/host_sampler.c" -lm
chmod 755 "$ROOT/bin/host-sampler"
export ANDROID_HW_BRIDGE="$ROOT"
if "$ROOT/bin/build-gpu-clock.sh"; then
  echo 'GPU clock sampler: READY'
else
  echo 'GPU clock sampler: BUILD FAILED (other bridge metrics will still work)' >&2
  rm -f "$ROOT/bin/gpu-clock-probe"
fi
bash "$ROOT/bin/collector.sh" start
sleep 2
bash "$ROOT/bin/collector.sh" doctor
printf '\nAndroid Hardware Bridge v1.2 installed: %s\nUbuntu path: /tmp/android-hw-bridge\n' "$ROOT"
