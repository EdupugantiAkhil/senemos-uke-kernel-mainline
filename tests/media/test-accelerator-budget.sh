#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(dirname "$(realpath -e "$0")")
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
cd "$temp"
window() {
    local n f d
    printf 'WINDOW uhd-60 %064d kernel 100 30\n' 1
    for d in policy0 policy3 policy7 gpu; do
        printf 'LIMIT START %s schedutil 100000000 200000000\n' "$d"
    done
    for d in policy0 policy3 policy7 gpu; do
        printf 'START %s 100000000 10\nSTART %s 200000000 0\n' "$d" "$d"
    done
    for ((n=$1;n<=$1+30;n++)); do
        printf 'CONDITION 533 340\nDISCHARGE_SAMPLE %d.00 %d.02 -4000000 1500000 0 0 0\n' "$n" "$n"
    done
    for d in policy0 policy3 policy7 gpu; do
        f=3010
        if [[ $d == gpu ]]; then f=30010; fi
        printf 'STOP %s 100000000 %s\nSTOP %s 200000000 0\n' "$d" "$f" "$d"
    done
    for d in policy0 policy3 policy7 gpu; do
        printf 'LIMIT STOP %s schedutil 100000000 200000000\n' "$d"
    done
    echo END
}
compare() { "$here/accelerator-budget.sh" base trial >out 2>err; }
check() {
    local status=0
    sed "$2" original >trial
    compare || status=$?
    if [[ $status != "$1" ]]; then
        cat out err >&2
        echo "Unexpected status $status for $2" >&2
        exit 1
    fi
}
window 20 >base
window 60 >original
check 0 ''
grep -Fxq 'mean_watts baseline=4.000000 candidate=4.000000' out
check 0 's/-4000000/-3000000/'
check 1 's/-4000000/-4000001/'
for d in policy0 policy3 policy7 gpu; do
    check 1 "/^STOP $d /s/200000000 0/200000000 1/"
done
check 65 's/-4000000/4000000/'
check 65 's/CONDITION 533/CONDITION 534/'
check 65 's/533 340/533 351/'
check 65 '/^DISCHARGE_SAMPLE 70/d'
check 65 's/^STOP policy0 100000000 3010/STOP policy0 100000000 1/'
check 65 's/30010/23000/'
check 65 's/uhd-60/fhd-60/'
check 65 '/^END/d'
check 65 '/^START policy7 200/d'
check 65 '/^STOP gpu/d'
check 65 '/^LIMIT START gpu/d'
check 65 's/^LIMIT STOP policy7 schedutil/LIMIT STOP policy7 performance/'
check 65 '/^LIMIT STOP policy0 /s/200000000/210000000/'
check 65 '/^LIMIT /s/100000000/110000000/'
check 65 '/^LIMIT STOP policy3 /p'
check 65 '/^LIMIT /d'
cp base trial
if compare; then exit 1; fi
frames() {
    gawk -v start="$1" 'BEGIN {
        printf "OUTPUT uhd-60 %064d 3840x2160 60\n",1
        for(i=0;i<1800;i++) {
            t=int(i*1000000/60)
            print "FRAME",i,t,start*1000000+15000+t
        }
        print "DRAINED",1800
    }'
}
frames 20 >base.frames
frames 60 >clock
check_video() {
    local status=0
    sed "$2" clock >trial.frames
    "$here/accelerator-budget.sh" --video60 base trial >out 2>err || status=$?
    if ((status != $1)); then
        cat out err >&2
        echo "Unexpected video status $status for $2" >&2
        exit 1
    fi
}
cp original trial
check_video 0 ''
grep -Fqx 'joules_per_frame baseline=0.066667 candidate=0.066667' out
sed '/^LIMIT /d' base >legacy
sed '/^LIMIT /d' original >other
"$here/accelerator-budget.sh" legacy other >out
cp base.frames legacy.frames
cp trial.frames other.frames
if "$here/accelerator-budget.sh" --video60 legacy other >out 2>err; then exit 1; fi
check_video 65 '/^FRAME 91 /d'
check_video 65 's/^FRAME 91 /FRAME 90 /'
check_video 65 's/^FRAME 91 [0-9]*/FRAME 91 4/'
check_video 65 's/^FRAME 91 .*/FRAME 91 1516666 65000000/'
check_video 65 's/3840x2160/1920x1080/'
check_video 65 's/uhd-60/fhd-60/'
check_video 65 's/0001 /0002 /'
check_video 65 '/^DRAINED/d'
check_video 65 's/DRAINED 1800/DRAINED 1799/'
check_video 65 '/^FRAME 1799 /d;s/DRAINED 1800/DRAINED 1799/'
check_video 65 '/^FRAME 1799 /p'
check_video 65 '/^DRAINED/p'
check_video 65 's/^FRAME 0 0 .*/FRAME 0 0 60009000/'
check_video 65 's/^FRAME 1799 .*/FRAME 1799 29983333 90020000/'
sed 's/-4000000/-4000001/' original >trial
check_video 1 ''
sed 's/-4000000/-3000000/' original >trial
check_video 65 '/^FRAME 110 /d'
# Equal mean watts over a slightly longer measured interval, with the
# same frame count, still spends more energy per delivered frame.
sed 's/90.00 90.02/90.01 90.03/' original >trial
gawk '$1=="FRAME" {$4+=9000} 1' clock >trial.frames
status=0
"$here/accelerator-budget.sh" --video60 base trial >out 2>err || status=$?
test "$status" = 1
grep -Fxq 'mean_watts baseline=4.000000 candidate=4.000000' out
grep -Fxq 'joules_per_frame baseline=0.066667 candidate=0.066689' out
sed -i 's/3840x2160/1920x1080/' base.frames clock
cp original trial
check_video 0 ''
unlink base.frames
check_video 65 ''
echo 'Validated complete 60 fps delivery against discharging windows'
# Exercise the actual kernel table formats, including the GPU current row.
mkdir -p cpu/{policy0,policy3,policy7}/stats
for d in policy0 policy3 policy7; do
    printf '364800 100\n441600 2\n' >"cpu/$d/stats/time_in_state"
    echo schedutil >"cpu/$d/scaling_governor"
    echo 364800 >"cpu/$d/scaling_min_freq"
    echo 1900800 >"cpu/$d/scaling_max_freq"
done
mkdir adreno
echo simple_ondemand >adreno/governor
echo 255000000 >adreno/min_freq
echo 950000000 >adreno/max_freq
cat >gpu <<'TABLE'
     From  :   To
           : 255000000 353000000   time(ms)
* 255000000:         0        12      3400
  353000000:        12         0       420
Total transition : 24
TABLE
sed -e 's@/sys/devices/system/cpu/cpufreq/@cpu/@g' \
    -e 's@/sys/class/devfreq/3d00000.qcom,kgsl-3d0/trans_stat@gpu@g' \
    -e 's@/sys/class/devfreq/3d00000.qcom,kgsl-3d0@adreno@g' \
    "$here/accelerator-budget.sh" >collector
source ./collector
accelerator_limits START >limits
grep -Fxq 'LIMIT START policy3 schedutil 364800000 1900800000' limits
grep -Fxq 'LIMIT START gpu simple_ondemand 255000000 950000000' limits
echo 1000 >adreno/max_freq
if accelerator_limits STOP >limits; then exit 1; fi
accelerator_counters START >data
[[ $(wc -l <data) == 8 ]]
grep -Fxq 'START policy3 364800000 100' data
grep -Fxq 'START gpu 255000000 3400' data
sed -i '/Total/d' gpu
if accelerator_counters STOP >/dev/null; then exit 1; fi
echo 'Validated paired energy and frequency checks'

# A complete reading can take more than 50 ms. Advance a simulated clock
# while measuring. Verify that the cost does not accumulate for 30 s.
(
    sed -e 's@/proc/uptime@uptime@g' \
        -e 's@/sys/class/backlight/uke-backlight/actual_brightness@backlight@g' \
        -e 's@/sys/class/power_supply/qcom-battmgr-bat/temp@temperature@g' \
        "$here/accelerator-budget.sh" >timed
    source ./timed
    accelerator_limits() { :; }
    accelerator_counters() { :; }
    echo 533 >backlight
    echo 310 >temperature
    clock_now() { printf '%d.%02d' "$((ticks/100))" "$((ticks%100))"; }
    advance() {
        ticks=$((ticks + $1))
        printf '%s 0.00\n' "$(clock_now)" >uptime
    }
    sleep() {
        local delay=${1%s}
        [[ $delay == 1 ]] && delay=1.00
        [[ $delay =~ ^[01][.][0-9]{2}$ ]] || return 1
        advance "$((10#${delay/./}))"
    }
    read_discharge_sample() {
        local start
        start=$(clock_now)
        advance "$cost"
        printf 'DISCHARGE_SAMPLE %s %s -1100000 4000000 0 0 0\n' "$start" "$(clock_now)"
    }
    ticks=9876 cost=6
    advance 0
    sample_accelerator_budget timed 30 >measured
    awk '$1=="DISCHARGE_SAMPLE" {if ($2!=98.76+n++) bad++} END {exit bad||n!=31}' measured
    ticks=9876 cost=101
    advance 0
    if sample_accelerator_budget timed 30 >late; then exit 1; fi
    test "$(grep -c '^DISCHARGE_SAMPLE ' late)" = 1
)
echo 'Validated absolute sampling deadlines and refused missed intervals'
