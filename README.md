# Android Hardware Bridge v1.1

No-root Android hardware telemetry bridge for Termux + Ubuntu/chroot-ng. Target validation: Xiaomi Poco F6 / Adreno 735, Android 16, unrooted app UID. v1.0 keeps the v0.9 KGSL hardware-counter GPU clock probe and improves GPU busy accounting and Linux-facing data interfaces.

## What v1.0 provides

- **GPU clock:** KGSL hardware-counter sampling (DroidDeck method), exported as Hz at `/sys/class/devfreq/gpu/cur_freq` and mirrored to KGSL devfreq paths. The probe samples every 250 ms.
- **GPU utilization:** when `/sys/class/kgsl/kgsl-3d0/gpubusy` is readable, calculate utilization from the *difference between consecutive cumulative busy/total samples*. The first sample is intentionally unavailable because there is no previous sample. Exported as percentage at `/sys/class/devfreq/gpu/load`, `/sys/class/devfreq/gpu/gpu_busy_percentage`, and KGSL compatibility paths.
- **GPU temperature:** readable Android thermal zones are mirrored with their original type and raw millidegree value.
- **CPU:** per-core online state and readable cpufreq attributes are mirrored. `/proc/stat` is synthesized from Android cpuidle idle-time counters and boot time. Since unprivileged Android does not expose Linux task accounting per core, busy ticks are placed in the `user` column; user/system/iowait breakdowns are not available and are not claimed.
- **Memory:** `/proc/meminfo` is copied from Android when readable.
- **Uptime/load:** `/proc/uptime` uses `CLOCK_BOOTTIME`; `/proc/loadavg` uses kernel `sysinfo()` load averages.
- **Network:** `/proc/net/dev` is generated from readable interface byte/packet counters.
- **Battery:** optional Termux:API data is exported using Linux power_supply units. `charge_full` is an estimate derived from charge counter and percentage because Termux:API does not provide a measured full-charge capacity.

Unavailable source metrics are omitted or reported unavailable. No synthetic GPU utilization, GPU VRAM, CPU frequency, or thermal values are invented.

## Important: htop and GPU load

`htop` does not have a generic Adreno GPU meter. It reads CPU/memory/process interfaces; it will not display GPU utilization just because a GPU sysfs file exists. v1.0 exports GPU load for applications that explicitly support devfreq/KGSL or can read `/sys/class/devfreq/gpu/load`. `android-hw gpu` is the built-in GPU diagnostic command.

This is a userspace compatibility layer implemented with `LD_PRELOAD`, not a real procfs/sysfs mount or kernel driver. Programs that use direct syscalls, static linking, or bypass the intercepted glibc pathname functions may not see virtual paths. It does not make Android's kernel behave like a full Linux kernel.

## Architecture

1. Termux runs `collector.sh`, `host-sampler`, and (when required) `gpu-clock-probe`.
2. Readable Android sources are copied into `$PREFIX/tmp/android-hw-bridge/tree`.
3. Ubuntu builds `libandroidhw.so` against glibc; the preload redirects selected `/proc` and `/sys` paths to the shared tree.

## Termux installation

Prerequisites:

```bash
pkg install -y clang git coreutils findutils awk
```

Optional battery telemetry:

```bash
pkg install termux-api
```

Unzip the package, then from its directory run:

```bash
bash ./bin/install-termux.sh
```

The installer compiles the Android/Bionic host sampler and builds the KGSL clock probe. It reuses `~/DroidDeck-gpu-clock` if available; otherwise it shallow-clones the required upstream source.

## Verify in Termux

```bash
bash "$PREFIX/tmp/android-hw-bridge/bin/collector.sh" status
bash "$PREFIX/tmp/android-hw-bridge/bin/collector.sh" doctor
bash "$PREFIX/tmp/android-hw-bridge/bin/android-hw" status
bash "$PREFIX/tmp/android-hw-bridge/bin/android-hw" gpu
```

## Ubuntu / chroot-ng

The chroot must bind Termux's temporary directory to `/tmp`, for example `-b "$TMPDIR:/tmp"`.

Inside Ubuntu:

```bash
apt update && apt install -y build-essential
bash /tmp/android-hw-bridge/bin/build-in-ubuntu.sh
```

Test CPU, memory, GPU clock, and GPU utilization:

```bash
ANDROID_HW_BRIDGE=/tmp/android-hw-bridge LD_PRELOAD=/tmp/android-hw-bridge/libandroidhw.so cat /proc/stat
ANDROID_HW_BRIDGE=/tmp/android-hw-bridge LD_PRELOAD=/tmp/android-hw-bridge/libandroidhw.so cat /proc/meminfo
ANDROID_HW_BRIDGE=/tmp/android-hw-bridge LD_PRELOAD=/tmp/android-hw-bridge/libandroidhw.so cat /sys/class/devfreq/gpu/cur_freq
ANDROID_HW_BRIDGE=/tmp/android-hw-bridge LD_PRELOAD=/tmp/android-hw-bridge/libandroidhw.so cat /sys/class/devfreq/gpu/load
ANDROID_HW_BRIDGE=/tmp/android-hw-bridge LD_PRELOAD=/tmp/android-hw-bridge/libandroidhw.so cat /sys/class/kgsl/kgsl-3d0/gpubusy
```

For htop, scope the preload to that process:

```bash
ANDROID_HW_BRIDGE=/tmp/android-hw-bridge LD_PRELOAD=/tmp/android-hw-bridge/libandroidhw.so htop
```

GPU diagnostics (works without LD_PRELOAD when run from the shared bridge directory):

```bash
bash /tmp/android-hw-bridge/bin/android-hw status
bash /tmp/android-hw-bridge/bin/android-hw gpu
```

## Controls

```bash
bash /tmp/android-hw-bridge/bin/collector.sh start|stop|once|status|doctor
```

## Known limitations

- GPU VRAM is not exported unless a readable KGSL/DRM memory accounting source is available. No VRAM number is guessed.
- GPU utilization requires readable KGSL `gpubusy`. If Android denies that node, `load` is absent/unavailable even while GPU clock sampling works.
- GPU clock is measured using the KGSL command-buffer counter technique. It is not the requested `gpuclk` target value.
- The probe has been observed on this Poco F6 at roughly 255–900 MHz in the supplied tests. This is an observed range, not a claimed hardware maximum; the user's reported 1100 MHz maximum is not assumed as a fixed value.
- `htop` does not natively display Adreno GPU utilization. Use a GPU-aware tool or `android-hw gpu` to read the exported metric.
- CPU `/proc/stat` is a compatibility approximation based on accessible cpuidle times; per-process accounting and user/system split cannot be reconstructed from the unprivileged Android app sandbox.
- Battery `charge_full` is estimated; omit it from decisions requiring measured design capacity.
- Direct syscalls, static binaries, and applications that bypass the intercepted libc functions may not see virtualized paths.

## Attribution

The GPU clock probe incorporates DroidDeck's public KGSL clock implementation (`app/src/main/cpp/gpuclock/kgsl_clock.c`) at build time. See [DroidDeck PR #1969](https://github.com/Droid-Deck/DroidDeck/pull/1969) and [DroidDeck](https://github.com/Droid-Deck/DroidDeck) for upstream source and licensing. Remaining bridge files are the Android Hardware Bridge project.


## v1.1 notes

- If Android denies the Termux app access to `/proc/vmstat`, the host sampler now creates a **partial, honest** `/proc/vmstat` from readable `/proc/meminfo` gauges (free/anonymous/mapped/shared/dirty/writeback/slab/page-table/kernel-stack/vmalloc/swap-cache pages). Values are converted to pages using the host page size.
- Kernel event counters such as `pgfault`, `pgmajfault`, `pgpgin`, `pgpgout`, `pswpin`, and `pswpout` are omitted when the host denies `/proc/vmstat`; they are not fabricated as zero.
- `opendir()` now opens the mapped physical directory explicitly before calling `fdopendir()`, avoiding libc implementations that bypass the library's `openat()` interposer.
- This remains an LD_PRELOAD compatibility layer, not a real sysfs/procfs mount. Static or setuid binaries and applications that bypass libc may not see the virtual files.

## v1.2 `/proc/vmstat` behavior

The sampler first copies the real Android host `/proc/vmstat` verbatim when it is readable. This is the only source for authentic cumulative event counters such as `pgfault`, `pgmajfault`, `pgpgin`, `pgpgout`, `pswpin`, `pswpout`, `pgscan_*` and `pgsteal_*`.

On unrooted Android builds that deny `/proc/vmstat`, the fallback exports only the seven memory gauges that can be derived from readable `/proc/meminfo`, converted from kB to base pages: `nr_free_pages`, `nr_active_anon`, `nr_inactive_anon`, `nr_active_file`, `nr_inactive_file`, `nr_unevictable`, and `nr_slab_reclaimable`. The event counters are omitted, not fabricated or zero-filled. See `/proc/vmstat.status` for the active source and missing fields. No unprivileged userspace implementation can recover the global kernel event counters when every kernel interface exposing them is permission-denied.

For local testing only, `ANDROID_HW_MEMINFO_SOURCE=/path/to/meminfo` overrides the meminfo input. The default on-device source remains `/proc/meminfo`.
