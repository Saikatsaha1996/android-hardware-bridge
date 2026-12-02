#!/data/data/com.termux/files/usr/bin/bash
set -u
umask 022

PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"

if [ -n "${ANDROID_HW_BRIDGE:-}" ]; then
    ROOT="$ANDROID_HW_BRIDGE"
elif [ -d /tmp/android-hw-bridge/tree ]; then
    ROOT=/tmp/android-hw-bridge
else
    ROOT="$PREFIX/tmp/android-hw-bridge"
fi

TREE="$ROOT/tree"
PIDFILE="$ROOT/collector.pid"
SAMPLER_PID="$ROOT/sampler.pid"
GPU_PIDFILE="$ROOT/gpu-clock.pid"
LOG="$ROOT/collector.log"
GPU_LOG="$ROOT/gpu-clock.log"
INTERVAL="${INTERVAL:-1}"

CPU_SRC=/sys/devices/system/cpu
CPU_OUT="$TREE/sys/devices/system/cpu"
THERMAL_SRC=/sys/class/thermal
THERMAL_OUT="$TREE/sys/class/thermal"
GPU_SRC=/sys/class/kgsl/kgsl-3d0
GPU_OUT="$TREE/sys/class/kgsl/kgsl-3d0"
GPU_DEVFREQ_OUT="$TREE/sys/class/devfreq/gpu"

mkdir -p \
    "$TREE/proc/net" \
    "$CPU_OUT" \
    "$GPU_OUT/devfreq" \
    "$GPU_DEVFREQ_OUT" \
    "$THERMAL_OUT" \
    "$TREE/sys/class/power_supply/battery"

# Copy complete files (meminfo, vmstat, multi-line attributes).
atomic_copy() {
    local src="$1" dst="$2" tmp="${2}.tmp.$$"
    [ -r "$src" ] || return 1

    cat "$src" > "$tmp" 2>/dev/null || {
        rm -f "$tmp"
        return 1
    }

    mv -f "$tmp" "$dst"
}

# Fast atomic copy for single-line sysfs attributes.
# umask 022 creates files with mode 0644 without chmod on every sample.
atomic_line_copy() {
    local src="$1" dst="$2" tmp="${2}.tmp.$$" value=""

    [ -r "$src" ] || return 1

    if IFS= read -r value < "$src" 2>/dev/null; then
        :
    elif [ -z "$value" ]; then
        return 1
    fi

    printf '%s\n' "$value" > "$tmp" || {
        rm -f "$tmp"
        return 1
    }

    mv -f "$tmp" "$dst"
}

# Atomically write an already-read value (no second sysfs read).
atomic_value() {
    local value="$1" dst="$2" tmp="${2}.tmp.$$"

    printf '%s\n' "$value" > "$tmp" || {
        rm -f "$tmp"
        return 1
    }

    mv -f "$tmp" "$dst"
}

put() {
    local dst="$1" tmp="${1}.tmp.$$"
    printf '%s\n' "$2" > "$tmp" || {
        rm -f "$tmp"
        return 1
    }
    mv -f "$tmp" "$dst"
}

read_one() {
    local src="$1" value=""
    [ -r "$src" ] || return 1

    if IFS= read -r value < "$src" 2>/dev/null; then
        printf '%s' "$value"
        return 0
    fi

    [ -n "$value" ] || return 1
    printf '%s' "$value"
}

# --------------------------------------------------------------------
# CPU: static topology/capabilities are copied only when absent.
# Dynamic frequency and online attributes are refreshed every cycle.
# --------------------------------------------------------------------

collect_cpu_static() {
    local d n f src dst

    for d in "$CPU_SRC"/cpu[0-9]*; do
        [ -d "$d" ] || continue
        n=${d##*/}
        dst="$CPU_OUT/$n"

        [ -d "$dst/cpufreq" ] || mkdir -p "$dst/cpufreq"
        [ -d "$dst/topology" ] || mkdir -p "$dst/topology"

        for f in core_id physical_package_id thread_siblings_list core_siblings_list; do
            src="$d/topology/$f"
            [ -e "$dst/topology/$f" ] || atomic_line_copy "$src" "$dst/topology/$f"
        done

        for f in cpu_capacity cpu_capacity_orig; do
            src="$d/$f"
            [ -e "$dst/$f" ] || atomic_line_copy "$src" "$dst/$f"
        done

        for f in scaling_min_freq scaling_max_freq cpuinfo_min_freq cpuinfo_max_freq scaling_available_governors affected_cpus related_cpus; do
            src="$d/cpufreq/$f"
            [ -e "$dst/cpufreq/$f" ] || atomic_copy "$src" "$dst/cpufreq/$f"
        done
    done

    for f in possible present kernel_max; do
        src="$CPU_SRC/$f"
        [ -e "$CPU_OUT/$f" ] || atomic_line_copy "$src" "$CPU_OUT/$f"
    done

    # Policy-level static attributes.
    for d in "$CPU_SRC"/cpufreq/policy[0-9]*; do
        [ -d "$d" ] || continue
        n=${d##*/}
        dst="$CPU_OUT/cpufreq/$n"
        [ -d "$dst" ] || mkdir -p "$dst"

        for f in affected_cpus related_cpus cpuinfo_min_freq cpuinfo_max_freq scaling_available_governors; do
            [ -e "$dst/$f" ] || atomic_copy "$d/$f" "$dst/$f"
        done
    done
}

collect_cpu() {
    local d n f src dst

    collect_cpu_static

    # Per-core dynamic attributes.
    for d in "$CPU_SRC"/cpu[0-9]*; do
        [ -d "$d" ] || continue
        n=${d##*/}
        dst="$CPU_OUT/$n"

        [ -d "$dst/cpufreq" ] || mkdir -p "$dst/cpufreq"

        [ -r "$d/online" ] && atomic_line_copy "$d/online" "$dst/online"

        for f in scaling_cur_freq cpuinfo_cur_freq scaling_min_freq scaling_max_freq scaling_governor; do
            src="$d/cpufreq/$f"
            [ -r "$src" ] && atomic_line_copy "$src" "$dst/cpufreq/$f"
        done
    done

    for f in online; do
        [ -r "$CPU_SRC/$f" ] && atomic_line_copy "$CPU_SRC/$f" "$CPU_OUT/$f"
    done

    # Policy-level dynamic attributes.
    for d in "$CPU_SRC"/cpufreq/policy[0-9]*; do
        [ -d "$d" ] || continue
        n=${d##*/}
        dst="$CPU_OUT/cpufreq/$n"
        [ -d "$dst" ] || mkdir -p "$dst"

        for f in scaling_cur_freq scaling_min_freq scaling_max_freq cpuinfo_cur_freq scaling_governor; do
            [ -r "$d/$f" ] && atomic_line_copy "$d/$f" "$dst/$f"
        done
    done
}

# --------------------------------------------------------------------
# GPU
# --------------------------------------------------------------------

clear_gpu_load() {
    rm -f \
        "$GPU_OUT/gpu_busy_percentage" \
        "$GPU_OUT/gpu_utilization" \
        "$GPU_OUT/devfreq/gpu_load" \
        "$GPU_OUT/devfreq/load" \
        "$GPU_DEVFREQ_OUT/load" \
        "$GPU_DEVFREQ_OUT/gpu_busy_percentage"
}

collect_gpu() {
    local s="$GPU_SRC" d="$GPU_OUT"
    local f x name val cur="" minv="" maxv="" gov="" probe_used=0
    local avail="" probe_cur="$GPU_DEVFREQ_OUT/cur_freq"

    mkdir -p "$d/devfreq" "$GPU_DEVFREQ_OUT"

    # Native KGSL attributes. gpubusy is read below exactly once.
    for f in gpu_model gpu_busy_percentage gpuclk gpuclk_mhz \
        gpu_available_frequencies gpu_max_clock_mhz gpu_min_clock_mhz \
        max_gpuclk gpumem_mapped page_alloc mapped page_alloc_max memstore; do
        [ -r "$s/$f" ] && atomic_copy "$s/$f" "$d/$f"
    done

    # Native Android devfreq source, if available.
    for x in /sys/class/devfreq/*; do
        [ -d "$x" ] || continue
        name=${x##*/}

        case "$name" in
            *kgsl*|*KGSL*|*gpu*|*GPU*|*adreno*|*Adreno*)
                if [ -r "$x/cur_freq" ]; then
                    val=$(read_one "$x/cur_freq" 2>/dev/null || true)
                    case "$val" in
                        ''|*[!0-9]*) ;;
                        *) cur="$val" ;;
                    esac
                fi

                for f in available_frequencies min_freq max_freq governor; do
                    if [ -r "$x/$f" ]; then
                        atomic_copy "$x/$f" "$d/devfreq/$f"
                        atomic_copy "$x/$f" "$GPU_DEVFREQ_OUT/$f"

                        case "$f" in
                            available_frequencies) avail=1 ;;
                            min_freq) minv=1 ;;
                            max_freq) maxv=1 ;;
                            governor) gov=1 ;;
                        esac
                    fi
                done
                break
                ;;
        esac
    done

    # Fallback to the KGSL hardware-counter clock sampler.
    if [ -z "$cur" ] && [ -r "$probe_cur" ]; then
        val=$(read_one "$probe_cur" 2>/dev/null || true)
        case "$val" in
            ''|*[!0-9]*) ;;
            *)
                if [ "$val" -ge 50000000 ] 2>/dev/null &&
                   [ "$val" -le 2000000000 ] 2>/dev/null; then
                    cur="$val"
                    probe_used=1
                fi
                ;;
        esac
    fi

    # Last-resort requested/target clock.
    if [ -z "$cur" ] && [ -r "$s/gpuclk" ]; then
        val=$(read_one "$s/gpuclk" 2>/dev/null || true)
        case "$val" in
            ''|*[!0-9]*) ;;
            *) cur="$val" ;;
        esac
    fi

    if [ -n "$cur" ]; then
        put "$d/devfreq/cur_freq" "$cur"

        if [ "$probe_used" -eq 1 ]; then
            put "$d/clock_source" "KGSL hardware counters (DroidDeck method)"
        else
            put "$GPU_DEVFREQ_OUT/cur_freq" "$cur"
            put "$d/clock_source" "Android devfreq/sysfs"
        fi

        put "$d/gpuclk" "$cur"
        put "$d/gpuclk_mhz" "$((cur / 1000000))"
    else
        rm -f "$d/devfreq/cur_freq" "$GPU_DEVFREQ_OUT/cur_freq" \
            "$d/gpuclk" "$d/gpuclk_mhz"
    fi

    # KGSL busy/total: each read is a driver's latest time-window snapshot.
    if [ -r "$s/gpubusy" ]; then
        local sample="" busy="" total=""
        local tenths whole decimal val

        if IFS= read -r sample < "$s/gpubusy" 2>/dev/null; then
            :
        fi

        atomic_value "$sample" "$d/gpubusy"

        if [[ "$sample" =~ ^[[:space:]]*([0-9]+)[[:space:]]+([0-9]+)[[:space:]]*$ ]]; then
            busy="${BASH_REMATCH[1]}"
            total="${BASH_REMATCH[2]}"

            if [ "$total" -gt 0 ] 2>/dev/null &&
               [ "$busy" -le "$total" ] 2>/dev/null; then

                # Calculate busy / total directly, to one decimal place.
                tenths=$(((busy * 1000 + total / 2) / total))
                [ "$tenths" -gt 1000 ] && tenths=1000

                whole=$((tenths / 10))
                decimal=$((tenths % 10))
                val="${whole}.${decimal}"

                put "$d/gpu_busy_percentage" "$val"
                put "$d/gpu_utilization" "$val"
                put "$d/devfreq/gpu_load" "$val"
                put "$d/devfreq/load" "$val"
                put "$GPU_DEVFREQ_OUT/load" "$val"
                put "$GPU_DEVFREQ_OUT/gpu_busy_percentage" "$val"
            else
                # No valid time window (for example, 0 0).
                clear_gpu_load
            fi
        else
            clear_gpu_load
        fi
    else
        clear_gpu_load
    fi
}

# --------------------------------------------------------------------
# Thermal: type is copied once; temperature is refreshed each cycle.
# --------------------------------------------------------------------

collect_thermal() {
    local d n dst

    for d in "$THERMAL_SRC"/thermal_zone*; do
        [ -r "$d/type" ] && [ -r "$d/temp" ] || continue

        n=${d##*/}
        dst="$THERMAL_OUT/$n"

        [ -d "$dst" ] || mkdir -p "$dst"

        [ -e "$dst/type" ] || atomic_line_copy "$d/type" "$dst/type"
        atomic_line_copy "$d/temp" "$dst/temp"
    done
}

# --------------------------------------------------------------------
# Battery: preserve original Termux:API mapping and units.
# --------------------------------------------------------------------

collect_battery() {
    local d="$TREE/sys/class/power_supply/battery"
    local json="$ROOT/battery.json"

    mkdir -p "$d" "$TREE/run/udev/data"
    command -v termux-battery-status >/dev/null 2>&1 || return

    termux-battery-status > "$json.tmp" 2>/dev/null &&
        mv -f "$json.tmp" "$json" || return

    command -v python3 >/dev/null 2>&1 || return

    python3 - "$json" "$d" "$TREE/run/udev/data/+power_supply:battery" <<'PYBAT'
import json,sys,os,tempfile

j=json.load(open(sys.argv[1]))
d=sys.argv[2]
udev_path=sys.argv[3]

def put_in_dir(target_dir,k,v):
    if v is None:
        return
    fd,t=tempfile.mkstemp(prefix=k+'.',dir=target_dir)
    with os.fdopen(fd,'w') as f:
        f.write(str(v)+'\n')
    os.chmod(t,0o644)
    os.replace(t,os.path.join(target_dir,k))

def put_atomic_file(target_file,content):
    parent=os.path.dirname(target_file)
    os.makedirs(parent,exist_ok=True)
    fd,t=tempfile.mkstemp(prefix='.udev.',dir=parent)
    with os.fdopen(fd,'w') as f:
        f.write(content)
    os.chmod(t,0o644)
    os.replace(t,target_file)

def integer(v):
    try:
        return int(float(v))
    except (TypeError,ValueError):
        return None

def tenths(v):
    try:
        return int(round(float(v)*10))
    except (TypeError,ValueError):
        return None

pct=integer(j.get('percentage'))
temp=tenths(j.get('temperature'))

# Termux:API voltage is mV; Linux power_supply uses microvolts.
vol=integer(j.get('voltage'))
vol=None if vol is None else vol*1000

# Termux:API current is already microamps.
cur=integer(j.get('current'))
cur_avg=integer(j.get('current_average'))

raw=str(j.get('status','Unknown')).strip().lower()

if cur is not None:
    cur=-abs(cur) if raw == 'discharging' else abs(cur)
if cur_avg is not None:
    cur_avg=-abs(cur_avg) if raw == 'discharging' else abs(cur_avg)

power=None if vol is None or cur is None else abs(vol*cur)//1000000

charge_now=integer(j.get('charge_counter'))

# Estimated from current charge and percentage; not design capacity.
charge_full=None
if charge_now is not None and pct is not None and pct > 0:
    charge_full=int(round(charge_now*100.0/pct))

cycle=integer(j.get('cycle'))

status={
    'charging':'Charging',
    'discharging':'Discharging',
    'full':'Full',
    'not_charging':'Not charging'
}.get(raw,raw.capitalize())

plug=str(j.get('plugged','')).strip().lower()
online=1 if plug in (
    '1','true','ac','usb','wireless',
    'plugged_ac','plugged_usb','plugged_wireless'
) else 0

health=str(j.get('health','Good')).replace('_',' ').title()
tech=str(j.get('technology','Li-ion'))

for k,v in [
    ('capacity',pct),('status',status),('temp',temp),
    ('voltage_now',vol),('current_now',cur),('current_avg',cur_avg),
    ('power_now',power),('charge_now',charge_now),
    ('charge_full',charge_full),('cycle_count',cycle),
    ('health',health),('online',online),('type','Battery'),
    ('present',1),('technology',tech)
]:
    put_in_dir(d,k,v)

u=[
    'POWER_SUPPLY_NAME=battery',
    'POWER_SUPPLY_TYPE=Battery',
    f'POWER_SUPPLY_STATUS={status}',
    f'POWER_SUPPLY_HEALTH={health}',
    'POWER_SUPPLY_PRESENT=1',
    f'POWER_SUPPLY_ONLINE={online}'
]

udev_props=[
    'S:class/power_supply/battery',
    'E:SUBSYSTEM=power_supply',
    'E:DEVTYPE=power_supply',
    'E:POWER_SUPPLY_NAME=battery',
    'E:POWER_SUPPLY_TYPE=Battery',
    f'E:POWER_SUPPLY_STATUS={status}',
    f'E:POWER_SUPPLY_HEALTH={health}',
    'E:POWER_SUPPLY_PRESENT=1',
    f'E:POWER_SUPPLY_ONLINE={online}'
]

for k,v in [
    ('CAPACITY',pct),('TEMP',temp),('VOLTAGE_NOW',vol),
    ('CURRENT_NOW',cur),('CURRENT_AVG',cur_avg),
    ('POWER_NOW',power),('CHARGE_NOW',charge_now),
    ('CHARGE_FULL',charge_full),('CYCLE_COUNT',cycle)
]:
    if v is not None:
        u.append(f'POWER_SUPPLY_{k}={v}')
        udev_props.append(f'E:POWER_SUPPLY_{k}={v}')

u.append('POWER_SUPPLY_TECHNOLOGY='+tech)
udev_props.append('E:POWER_SUPPLY_TECHNOLOGY='+tech)

put_in_dir(d,'uevent','\n'.join(u))
put_atomic_file(udev_path,'\n'.join(udev_props)+'\n')
PYBAT
}

# --------------------------------------------------------------------
# Network: use Bash read instead of cat for each sysfs counter.
# --------------------------------------------------------------------

collect_network() {
    local d n rx tx rp tp out="$TREE/proc/net/dev"
    local tmp="$TREE/proc/net/dev.tmp.$$"

    {
        printf 'Inter-|   Receive                                                |  Transmit\n'
        printf ' face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n'

        for d in /sys/class/net/*; do
            [ -d "$d" ] || continue
            n=${d##*/}

            rx=$(read_one "$d/statistics/rx_bytes" 2>/dev/null || echo 0)
            rp=$(read_one "$d/statistics/rx_packets" 2>/dev/null || echo 0)
            tx=$(read_one "$d/statistics/tx_bytes" 2>/dev/null || echo 0)
            tp=$(read_one "$d/statistics/tx_packets" 2>/dev/null || echo 0)

            printf '%6s: %7s %7s 0 0 0 0 0 0 %7s %7s 0 0 0 0 0 0\n' \
                "$n" "$rx" "$rp" "$tx" "$tp"
        done
    } > "$tmp"

    mv -f "$tmp" "$out"
}

# --------------------------------------------------------------------
# Main snapshot
# --------------------------------------------------------------------

# Independent polling intervals (seconds).
THERMAL_INTERVAL=3
BATTERY_INTERVAL=15
LAST_THERMAL=-999999
LAST_BATTERY=-999999

collect_once() {
    local now="$SECONDS"

    [ -r /proc/meminfo ] && atomic_copy /proc/meminfo "$TREE/proc/meminfo"
    [ -r /proc/vmstat ] && atomic_copy /proc/vmstat "$TREE/proc/vmstat"

    collect_cpu
    collect_gpu
    collect_network

    if (( now - LAST_THERMAL >= THERMAL_INTERVAL )); then
        collect_thermal
        LAST_THERMAL="$now"
    fi

    if (( now - LAST_BATTERY >= BATTERY_INTERVAL )); then
        collect_battery
        LAST_BATTERY="$now"
    fi
}

# --------------------------------------------------------------------
# GPU hardware-counter clock sampler
# --------------------------------------------------------------------

gpu_probe_start() {
    local probe="$ROOT/bin/gpu-clock-probe"
    local readable=0 x name pid=""

    [ -x "$probe" ] || {
        echo 'GPU clock sampler binary not installed'
        return 0
    }

    if [ -f "$GPU_PIDFILE" ]; then
        pid=$(cat "$GPU_PIDFILE" 2>/dev/null || true)
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            return 0
        fi
        rm -f "$GPU_PIDFILE"
    fi

    [ -r /sys/class/kgsl/kgsl-3d0/gpuclk ] && readable=1

    for x in /sys/class/devfreq/*; do
        [ -d "$x" ] || continue
        name=${x##*/}

        case "$name" in
            *kgsl*|*KGSL*|*gpu*|*GPU*|*adreno*|*Adreno*)
                [ -r "$x/cur_freq" ] && readable=1
                ;;
        esac
    done

    if [ "$readable" -eq 1 ]; then
        echo 'GPU clock: readable native sysfs source found; KGSL probe not started'
        return 0
    fi

    "$probe" "$GPU_DEVFREQ_OUT/cur_freq" 250 >>"$GPU_LOG" 2>&1 &
    echo $! > "$GPU_PIDFILE"
    echo "GPU KGSL hardware-counter sampler started PID $(cat "$GPU_PIDFILE")"
}

# --------------------------------------------------------------------
# Start / stop / status
# --------------------------------------------------------------------

start() {
    local pid=""

    if [ -f "$PIDFILE" ]; then
        pid=$(cat "$PIDFILE" 2>/dev/null || true)
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            echo "collector already running PID $pid"
            gpu_probe_start
            return
        fi
        rm -f "$PIDFILE"
    fi

    (
        trap 'rm -f "$PIDFILE"; exit 0' INT TERM HUP
        while :; do
            collect_once
            sleep "$INTERVAL"
        done
    ) >>"$LOG" 2>&1 &

    echo $! > "$PIDFILE"

    if [ -x "$ROOT/bin/host-sampler" ]; then
        local spid=""
        if [ -f "$SAMPLER_PID" ]; then
            spid=$(cat "$SAMPLER_PID" 2>/dev/null || true)
        fi

        if [ -z "$spid" ] || ! kill -0 "$spid" 2>/dev/null; then
            "$ROOT/bin/host-sampler" "$ROOT" >>"$LOG" 2>&1 &
            echo $! > "$SAMPLER_PID"
        fi
    fi

    gpu_probe_start
    echo "Android virtual hardware tree updating: $TREE"
}

stop() {
    local f pid

    for f in "$PIDFILE" "$SAMPLER_PID" "$GPU_PIDFILE"; do
        if [ -f "$f" ]; then
            pid=$(cat "$f" 2>/dev/null || true)
            if [ -n "$pid" ]; then
                kill "$pid" 2>/dev/null || true
            fi
            rm -f "$f"
        fi
    done

    echo stopped
}

status() {
    local f pid

    for f in "$PIDFILE" "$SAMPLER_PID" "$GPU_PIDFILE"; do
        pid=""
        [ -f "$f" ] && pid=$(cat "$f" 2>/dev/null || true)

        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            echo "$(basename "$f"): running PID $pid"
        else
            echo "$(basename "$f"): stopped"
        fi
    done

    echo "GPU clock Hz: $(cat "$GPU_DEVFREQ_OUT/cur_freq" 2>/dev/null || echo unavailable)"
    echo "tree: $TREE"
}

doctor() {
    local f

    echo '=== host source permissions ==='
    for f in \
        /proc/meminfo \
        /sys/devices/system/cpu/online \
        /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq \
        /sys/class/kgsl/kgsl-3d0/gpu_model \
        /sys/class/kgsl/kgsl-3d0/gpubusy \
        /sys/class/thermal/thermal_zone22/temp; do

        [ -r "$f" ] && echo "OK $f" || echo "UNAVAILABLE $f"
    done

    echo '=== GPU clock probe ==='
    [ -x "$ROOT/bin/gpu-clock-probe" ] &&
        echo 'probe binary: OK' ||
        echo 'probe binary: MISSING'

    [ -r "$GPU_DEVFREQ_OUT/cur_freq" ] &&
        echo "probe/native clock: $(cat "$GPU_DEVFREQ_OUT/cur_freq") Hz" ||
        echo 'probe clock: waiting/unavailable'

    echo '=== virtual files ==='
    find "$TREE" -type f -print | sort
}

case "${1:-start}" in
    start)
        start
        ;;
    stop)
        stop
        ;;
    once)
        collect_once
        [ -x "$ROOT/bin/host-sampler" ] &&
            "$ROOT/bin/host-sampler" "$ROOT" once
        echo snapshot-updated
        ;;
    status)
        status
        ;;
    doctor)
        doctor
        ;;
    *)
        echo "Usage: $0 {start|stop|once|status|doctor}"
        exit 2
        ;;
esac
