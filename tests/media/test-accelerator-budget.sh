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
cp base trial
if compare; then exit 1; fi
# Exercise the actual kernel table formats, including the GPU current row.
mkdir -p cpu/{policy0,policy3,policy7}/stats
for d in policy0 policy3 policy7; do
    printf '364800 100\n441600 2\n' >"cpu/$d/stats/time_in_state"
done
cat >gpu <<'TABLE'
     From  :   To
           : 255000000 353000000   time(ms)
* 255000000:         0        12      3400
  353000000:        12         0       420
Total transition : 24
TABLE
sed -e 's@/sys/devices/system/cpu/cpufreq/@cpu/@g' \
    -e 's@/sys/class/devfreq/3d00000.qcom,kgsl-3d0/trans_stat@gpu@g' \
    "$here/accelerator-budget.sh" >collector
source ./collector
accelerator_counters START >data
[[ $(wc -l <data) == 8 ]]
grep -Fxq 'START policy3 364800000 100' data
grep -Fxq 'START gpu 255000000 3400' data
sed -i '/Total/d' gpu
if accelerator_counters STOP >/dev/null; then exit 1; fi
echo 'Validated paired energy and frequency checks'
