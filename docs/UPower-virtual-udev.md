# Experimental UPower virtual power_supply support

This change does **not** patch, replace, or rebuild UPower. It adds a userspace
`GUdev` compatibility layer to `libandroidhw.so`, so UPower can enumerate the bridge's synthetic
`/sys/class/power_supply/battery` device. It also watches the bridge's `uevent`
file and emits a userspace monitor notification when the collector refreshes it.

The shim is deliberately scoped to the `power_supply` subsystem. Other GUdev
queries are forwarded to the real guest `libgudev`; virtual change notifications
are emitted through the standard GUdev `uevent` signal.

## Apply and build

Apply the patch from the root of the `android-hardware-bridge` checkout:

```bash
git apply android-hw-bridge-virtual-udev.patch
```

Then, inside the Debian/Ubuntu guest (with the Termux shared directory bound at
`/tmp`):

```bash
bash /tmp/android-hw-bridge/bin/build-in-ubuntu.sh
```

The collector must be running in Termux so the battery snapshot and its
`uevent` file are refreshed:

```bash
bash "$PREFIX/tmp/android-hw-bridge/bin/collector.sh" start
```

## Enable only for the UPower daemon

Inside the guest, as root:

```bash
bash /tmp/android-hw-bridge/bin/upower-udev-enable.sh
```

This creates a systemd drop-in for `upower.service`; it does not change any
UPower executable, library, or package file. Verify:

```bash
upower -e
upower -d
```

The battery should appear as a UPower device if the installed UPower/GUdev
version uses the standard GUdev enumeration path.

To remove the preload and return to the stock service:

```bash
bash /tmp/android-hw-bridge/bin/upower-udev-disable.sh
```

## Important limitations

- This is an **experimental userspace emulation**, not a real kernel sysfs
  device and not a real kernel uevent. The bridge's `LD_PRELOAD` must be loaded
  into the UPower daemon process.
- The C shim was smoke-tested against the system `libgudev-1.0.so.0` for
  synthetic enumeration, sysfs attribute/property reads, and GUdev `uevent`
  notifications. A complete UPower integration test on the target Poco F6
  guest has not been performed yet.
- `charge_full` remains an estimate when sourced from Termux:API charge
  counter/percentage. It is not a measured design capacity.
- If UPower fails to start, the enable script automatically removes its
  drop-in and restarts the unmodified service. You can also run the disable
  script manually.
