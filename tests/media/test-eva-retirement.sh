#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
checker=$(dirname "$(realpath -e "$0")")/eva-retirement.awk
scratch=$(mktemp -d)
trap 'find "$scratch" -depth -delete' EXIT
cd "$scratch"
prefix='bash-982 [007] ...1. 120.000001:'

emit_unmap() {
    printf '%s unmap: IOMMU: iova=0x%016x - 0x%016x size=%d unmapped_size=%d\n' \
        "${3:-$prefix}" "$1" "$(($1+$2))" "$2" "$2"
}

fixture() {
    local i start size fn drain=${2:-0}
    local -a sizes=(0 4194304 3145728 11112448 211200 460800 460800 43520
                    460800 460800 43520 244 1024)
    if [[ $# == 4 ]];then
        sizes[4]=$3
        for i in 5 6 8 9;do sizes[i]=$4;done
    fi
    local -a order
    case "$1" in
        init) order=(1) ;;
        session) order=(2 1) ;;
        pair|video) order=(5 6 7 8 9 10 11 12 3 4 2 1) ;;
        *) return 1 ;;
    esac
    echo 'scope pid=982'
    echo start-trace
    for ((i=1; i<=${#order[@]}; i++)); do
        printf '%s dma_alloc: ab00000.qcom,cvp dir=BIDIRECTIONAL dma_addr=%x size=%d\n' \
            "$prefix" "$((0x50000000+(i<<24)))" "${sizes[i]}"
        if ((i==1)); then
            echo "$prefix uke_eva_dma_publish [sm7675_eva]"
            if ((drain)) && [[ $1 != init ]]; then
                echo "$prefix uke_eva_vpu5_open_session"
            fi
        elif ((drain && i==2)); then
            echo "$prefix eva_vpu5_session_exchange"
            echo "$prefix eva_vpu5_session_exchange"
        fi
    done
    if ((drain)); then
        if [[ $1 == pair || $1 == video ]]; then
            for fn in uke_eva_vpu5_start_dme eva_vpu5_session_exchange \
                      uke_eva_vpu5_submit_dme uke_eva_vpu5_submit_dme uke_eva_vpu5_stop_dme \
                      eva_vpu5_session_exchange eva_vpu5_session_exchange; do
                echo "$prefix $fn"
            done
        fi
        if [[ $1 != init ]]; then
            echo "$prefix uke_eva_vpu5_close_session"
            echo "$prefix eva_vpu5_session_exchange"
            echo "$prefix eva_vpu5_session_exchange"
            echo "$prefix eva_vpu5_idle_state"
            echo "$prefix eva_vpu5_idle_state"
        fi
        echo "$prefix uke_eva_pas_suspend"
    fi
    for fn in pas_stop power_shutdown vpu5_check_dma_idle vpu5_prepare_engine_stop \
              pas_retire dma_release; do
        echo "$prefix uke_eva_$fn [sm7675_eva]"
    done
    emit_unmap 0xffa00000 4096
    emit_unmap 0xff80f000 4096
    emit_unmap 0xffb00000 8192
    emit_unmap 0xfe500000 1048576
    for i in "${order[@]}"; do
        if ((i==1)); then
            emit_unmap 0xd0000000 1048576
            emit_unmap 0xd0400000 3145728
        fi
        start=$((0x50000000+(i<<24)))
        size=${sizes[i]}
        printf '%s dma_free: ab00000.qcom,cvp dir=BIDIRECTIONAL dma_addr=%x size=%d\n' \
            "$prefix" "$start" "$size"
        emit_unmap "$start" "$(((size+4095)&-4096))"
    done
    echo "$prefix uke_eva_power_off [sm7675_eva]"
    echo end-trace
    echo 'loss-counters 24 0'
    echo 'trace cleaned'
    echo 'faults 0'
}

reject_capture() {
    local rc=0
    gawk -v mode="$1" -f "$checker" "$2" >result 2>&1 || rc=$?
    test "$rc" = 65
    grep -q "${3:-Invalid EVA retirement}" result
}

changes=(
    '/uke_eva_pas_retire/d'
    's/uke_eva_power_off/uke_eva_dma_release/'
    '/dma_free:/d'
    's/unmapped_size=4194304/unmapped_size=0/'
    's/loss-counters 24 0/loss-counters 24 1/'
    's/trace cleaned/failed/'
    's/faults 0/faults 1/'
    's/dma_addr=51000000/dma_addr=51000001/'
    's/scope pid=982/scope pid=984/'
    '/uke_eva_power_shutdown/d'
    '/uke_eva_vpu5_check_dma_idle/d'
    '/uke_eva_dma_publish/d'
    '/uke_eva_pas_stop/s/120\.000001:/119.000001:/'
    '/uke_eva_dma_release/a LOST EVENTS'
    '/faults 0/a faults 1'
    's/0x00000000d0400000/0x00000000d0000000/'
    's/0x00000000ff80f000/0x00000000ff810000/'
)
for mode in init session pair video; do
    fixture "$mode" >"$mode.mock"
    gawk -v mode="$mode" -f "$checker" "$mode.mock"
    for change in "${changes[@]}"; do
        sed "$change" "$mode.mock" >invalid.mock
        reject_capture "$mode" invalid.mock
    done
    fixture "$mode" 1 >"$mode.drain"
    gawk -v drain=1 -v mode="$mode" -f "$checker" "$mode.drain"
    awk '{print} $5=="uke_eva_dma_publish" || $5=="uke_eva_vpu5_check_dma_idle" {
        print $1,$2,$3,$4,"dev_pm_genpd_set_hwmode"
    }' "$mode.drain" >hw
    check=(gawk -v handoff=1 -v drain=1 -v mode="$mode" -f "$checker")
    "${check[@]}" hw
    for change in '0,/dev_pm_genpd_set_hwmode/{/dev_pm_genpd_set_hwmode/d;}' \
                  '/uke_eva_vpu5_check_dma_idle/,$ { /dev_pm_genpd_set_hwmode/d; }' \
                  '/dev_pm_genpd_set_hwmode/p' \
                  '/uke_eva_pas_suspend/a bash-982 [007] ...1. 120.000001: dev_pm_genpd_set_hwmode'; do
        sed "$change" hw >invalid.mock
        rc=0
        "${check[@]}" invalid.mock >result 2>&1 || rc=$?
        test "$rc" = 65
    done
    rc=0
    gawk -v drain=1 -v mode="$mode" -f "$checker" "$mode.mock" >result 2>&1 || rc=$?
    test "$rc" = 65
done

echo 'PASS hardware handoff and takeback order, 16 malformed traces rejected'

# The ioctl must bracket exactly one pair. Refuse a different resolution,
# a selftest trace, a second call or an incorrectly sized allocation.
motion=(gawk -v mode=motion -v drain=1 -v handoff=1)
reject_motion() {
    local rc=0
    "${motion[@]}" -v geometry="$1" -f "$checker" "$2" >result 2>&1 || rc=$?
    test "$rc" = 65
}
while read -r geometry persist image; do
    fixture pair 1 "$persist" "$image" | awk '
        {print}
        /^start-trace$/ {print "bash-982 [007] ...1. 120.000001: sm7675_eva_motion_ioctl"}
        $5=="uke_eva_dma_publish" || $5=="uke_eva_vpu5_check_dma_idle" {
            print $1,$2,$3,$4,"dev_pm_genpd_set_hwmode"
        }' >motion.trace
    "${motion[@]}" -v geometry="$geometry" -f "$checker" motion.trace
    for other in 640x480 1280x720 1920x1080 3840x2160 4096x2160 '';do
        if [[ $other != "$geometry" ]];then reject_motion "$other" motion.trace;fi
    done
    for change in '/sm7675_eva_motion_ioctl/d' '/sm7675_eva_motion_ioctl/p' \
                  "/dma_alloc:/s/size=$image$/size=1/" "/dma_free:/s/size=$persist$/size=1/" \
                  '/uke_eva_power_off/a bash-982 [007] ...1. 120.000001: sm7675_eva_motion_ioctl'; do
        sed "$change" motion.trace >invalid.mock
        reject_motion "$geometry" invalid.mock
    done
done <<'LAYOUTS'
640x480 211200 460800
1280x720 231680 1413120
1920x1080 237824 3133440
3840x2160 276224 12533760
LAYOUTS
echo 'PASS four packed motion layouts and 40 invalid captures or geometries'

# Remove each required call in turn. A single ready sample is sufficient.
sed '0,/eva_vpu5_idle_state/{/eva_vpu5_idle_state/d;}' pair.drain >single
gawk -v drain=1 -v mode=pair -f "$checker" single
while read -r row; do
    sed "${row}d" single >missing
    rc=0
    gawk -v drain=1 -v mode=pair -f "$checker" missing >result 2>&1 || rc=$?
    test "$rc" = 65
done < <(awk '$5 ~ /^(uke_eva_vpu5_(open|start|submit|stop|close)|eva_vpu5_|uke_eva_pas_suspend)/ {print NR}' single)

# The interrupt inherits the task ID. Exercise both edges and partial overlaps.
for pos in 0x4afff000 0x4b000000 0xdafff000 0xffa00000 0xff80f000 \
           0xffaff000 0xffb00000 0xffb01000 0xfe4ff000 0xfe5ff000 0xf1000000; do
    emit_unmap "$pos" 8192 'bash-982 [001] b.s1. 120.000001:' >irq
    sed '/uke_eva_dma_publish/r irq' pair.mock >irq.mock
    if [[ $pos == 0xf1000000 ]]; then
        gawk -v mode=pair -f "$checker" irq.mock | grep -q 'disjoint_softirq=1'
        sed 's/b\.s1\./...../g' irq.mock >invalid.mock
        reject_capture pair invalid.mock 'unmap phase'
    else
        reject_capture pair irq.mock IRQ
    fi
done
echo "PASS $((4 * ${#changes[@]})) malformed records, 10 overlap probes and softirq classification"
