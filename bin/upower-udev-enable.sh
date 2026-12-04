#!/usr/bin/env bash
set -euo pipefail

ROOT="${ANDROID_HW_BRIDGE:-/tmp/android-hw-bridge}"
LIB="$ROOT/libandroidhw.so"
UNIT="upower.service"
DROPIN="/etc/systemd/system/${UNIT}.d/20-android-hw-bridge.conf"

if [ "$(id -u)" -ne 0 ]; then
    echo "Run as root inside the Linux guest." >&2
    exit 1
fi
if [ ! -r "$LIB" ]; then
    echo "Missing $LIB; first run: bash $ROOT/bin/build-in-ubuntu.sh" >&2
    exit 1
fi
if ! command -v systemctl >/dev/null 2>&1 || ! systemctl cat "$UNIT" >/dev/null 2>&1; then
    echo "Could not find systemd unit $UNIT. No files were changed." >&2
    exit 1
fi

mkdir -p "$(dirname "$DROPIN")"
cat > "$DROPIN" <<EOF2
[Service]
PrivateTmp=false
Environment="ANDROID_HW_BRIDGE=$ROOT"
Environment="LD_PRELOAD=$LIB"
EOF2

systemctl daemon-reload
if ! systemctl restart "$UNIT"; then
    echo "UPower failed to restart with the virtual-udev shim; rolling back." >&2
    rm -f "$DROPIN"
    systemctl daemon-reload
    systemctl restart "$UNIT" || true
    exit 1
fi

if systemctl is-active --quiet "$UNIT"; then
    echo "Virtual power_supply udev shim enabled for $UNIT."
    echo "Check: upower -e && upower -d"
else
    echo "UPower did not become active. Rolling back the systemd drop-in." >&2
    rm -f "$DROPIN"
    systemctl daemon-reload
    systemctl restart "$UNIT" || true
    exit 1
fi
