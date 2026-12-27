#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Source with ../graphics-cadence/discharge-sample.sh inside an admitted
# tablet test. Call sample_accelerator_budget during each steady workload.
# Compare the two logs on the PC with this script baseline.tsv candidate.tsv.
# The label identifies identical input, required output and display mode.
# Validate output pixels, fences and delivery rate separately.
# Read policy bounds in Hz alongside the residency snapshots.
accelerator_limits() {
    local phase=$1 name p governor low high factor
    for name in policy0 policy3 policy7 gpu; do
        if [[ $name == gpu ]]; then
            p=/sys/class/devfreq/3d00000.qcom,kgsl-3d0
            factor=1
        else
            p=/sys/devices/system/cpu/cpufreq/$name
            factor=1000
        fi
        local prefix=
        if [[ $name != gpu ]]; then prefix=scaling_; fi
        governor=$(<"$p/${prefix}governor") || return
        low=$(<"$p/${prefix}min_freq") || return
        high=$(<"$p/${prefix}max_freq") || return
        [[ $governor =~ ^[A-Za-z0-9_-]+$ && $low =~ ^[0-9]{1,10}$ &&
           $high =~ ^[1-9][0-9]{0,9}$ ]] || return 65
        (( 10#$low <= 10#$high )) || return 65
        printf 'LIMIT %s %s %s %d %d\n' "$phase" "$name" "$governor" \
            "$((10#$low * factor))" "$((10#$high * factor))"
    done
}

accelerator_counters() {
    local phase=$1 name p freq ticks extra
    for name in policy0 policy3 policy7; do
        p=/sys/devices/system/cpu/cpufreq/$name
        while read -r freq ticks extra; do
            [[ -z $extra && $freq =~ ^[1-9][0-9]*$ && $ticks =~ ^[0-9]+$ ]] || return 65
            printf '%s %s %s000 %s\n' "$phase" "$name" "$freq" "$ticks"
        done <"$p/stats/time_in_state" || return
    done
    awk -v phase="$phase" '
        $NF=="time(ms)" {n=NF-2; for(i=1;i<=n;i++) f[i]=$(i+1);next}
        $1=="Total" && $2=="transition" {done++;next}
        n {
            sub(/^[[:space:]]*[*]/," ")
            if (NF!=n+2 || $1!=f[++count]":" || $NF!~/^[0-9]+$/) exit 65
            print phase, "gpu", f[count], $NF
        }
        END {if (!n || count!=n || done!=1) exit 65}' \
        /sys/class/devfreq/3d00000.qcom,kgsl-3d0/trans_stat
}

sample_accelerator_budget() (
    set -euo pipefail
    export LC_ALL=C
    local label=$1 seconds=$2 boot light temp n stamp ignored deadline delay
    [[ $label =~ ^[a-z0-9._-]{1,64}$ && $seconds =~ ^[1-9][0-9]{1,3}$ ]]
    (( seconds >= 30 && seconds <= 1800 ))
    boot=$(sha256sum /proc/sys/kernel/random/boot_id)
    light=/sys/class/backlight/uke-backlight/actual_brightness
    temp=/sys/class/power_supply/qcom-battmgr-bat/temp
    printf 'WINDOW %s %s %s %s %s\n' "$label" "${boot%% *}" "$(uname -r)" "$(getconf CLK_TCK)" "$seconds"
    accelerator_limits START || exit
    accelerator_counters START || exit
    # /proc/uptime and the sample bounds use the same boot clock. Sleeping
    # a full second after each read would include all read latencies.
    read -r stamp ignored </proc/uptime || exit
    [[ $stamp =~ ^[0-9]+[.][0-9]{2}$ ]] || exit 65
    deadline=$((10#${stamp/./}))
    for ((n=0;n<=seconds;n++)); do
        printf 'CONDITION %s %s\n' "$(<"$light")" "$(<"$temp")"
        read_discharge_sample || exit
        if (( n<seconds )); then
            read -r stamp ignored </proc/uptime || exit
            [[ $stamp =~ ^[0-9]+[.][0-9]{2}$ ]] || exit 65
            deadline=$((deadline+100))
            delay=$((deadline-10#${stamp/./}))
            (( delay>0 && delay<=100 )) || exit 65
            printf -v delay '%d.%02d' "$((delay/100))" "$((delay%100))"
            sleep "$delay" || exit
        fi
    done
    accelerator_counters STOP || exit
    accelerator_limits STOP || exit
    echo END
)

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    set -euo pipefail
    export LC_ALL=C
    video=0
    if [[ ${1:-} == --video60 ]]; then
        shift
        video=1
        [[ $# == 2 && -f $1.frames && -f $2.frames && ! $1.frames -ef $2.frames ]] || exit 65
    fi
    [[ $# == 2 && -f $1 && -f $2 && ! $1 -ef $2 ]]
    here=$(dirname "$(realpath -e "$0")")
    for log in "$@"; do
        gawk -v max_gap_s=1.5 -f "$here/../graphics-cadence/integrate-discharge.awk" <"$log"
    done
    gawk -v video="$video" -f "$here/accelerator-budget.awk" -- "$@"
fi
