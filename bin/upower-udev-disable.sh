#!/usr/bin/env bash
set -euo pipefail

UNIT="upower.service"
DROPIN="/etc/systemd/system/${UNIT}.d/20-android-hw-bridge.conf"

if [ "$(id -u)" -ne 0 ]; then
    echo "Run as root inside the Linux guest." >&2
    exit 1
fi
rm -f "$DROPIN"
systemctl daemon-reload
systemctl restart "$UNIT"
echo "Virtual-udev preload disabled; stock UPower service restarted."
