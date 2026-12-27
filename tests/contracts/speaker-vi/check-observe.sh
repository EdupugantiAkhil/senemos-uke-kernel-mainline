#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Feed the real observation path simulated procfs, sysfs and mixer state.
set -euo pipefail
here=$(dirname "$(realpath "$0")")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
sed '/^main() {/,$d' "$here/observe-223.sh" > run
cat >>run <<'MOCK'
pcm=pcm
dsp=dsp
observer=observer
owner=77
epoch_line='attempts=11 prepared=11 failed=0 running=1 vi_map_ack=1 tx_ack=1 rx_ack=1 last_error=0'
echo "$epoch_line" > dsp
echo -e 'frames 240\nmoments-v1 fixture' > observer
status() {
    printf 'state: RUNNING\nowner_pid   : %s\ntrigger_time: %s.000000000\nhw_ptr      : %s\n' "$@" > pcm
}
status 77 15 480
case $mode in
    mismatched) sed -i 's/prepared=11/prepared=10/' dsp ;;
    prior-fault) sed -i 's/failed=0/failed=1/' dsp ;;
    no-ack) sed -i 's/tx_ack=1/tx_ack=0/' dsp ;;
    closed) echo closed > pcm ;;
esac
timeout() {
    [[ $4 == cat && $5 == observer ]]
    echo read >> reads
    status 77 15 960
    case $mode in
        owner) status 76 15 960 ;;
        restarted) status 77 16 960 ;;
        stalled) status 77 15 480 ;;
        reset) status 77 15 0 ;;
        epoch) sed -i 's/=11/=12/g' dsp ;;
        timeout) return 124 ;;
        short) echo 'frames 16' > observer ;;
    esac
    cat "$observer"
}
control() {
    if [[ $1 == "$bad" && ( $mode == before || -s reads ) ]]; then
        echo unavailable
        return
    fi
    case $1 in
        'FS19xx Protection State'|'FS19xx DSP Enable State') echo 4 ;;
        'FS19xx DSP R25 Match') echo 2 ;;
        'FS19xx Factory R25 Separation') echo 3 ;;
        'Speaker Display Rotation') echo 0 ;;
        *' Digital Volume') echo 223 ;;
        *' Amplifier Status') echo 1,578,0,223 ;;
        *' Gain Qualification Status') echo off,on,on,on ;;
        *' Feedback Converter Status') echo on,on,on,on ;;
        *) return 1 ;;
    esac
}
observe
MOCK
mode=good bad='' bash run > result
cmp observer result
[[ $(wc -l <reads) == 1 ]]
cases=0
reject() {
    : > reads
    if mode=$1 bad="${2:-}" bash run > result; then
        echo "Unexpected success $*" >&2
        exit 1
    fi
    [[ ! -s result ]]
    case $1 in
        before|mismatched|prior-fault|no-ack|closed) [[ ! -s reads ]] ;;
        *) [[ $(wc -l <reads) == 1 ]] ;;
    esac
    ((++cases))
}
for failure in mismatched prior-fault no-ack closed owner restarted stalled reset epoch timeout short; do
    reject "$failure"
done
for when in before after; do
    for ctl in 'FS19xx Protection State' 'FS19xx DSP Enable State' 'FS19xx Factory R25 Separation' \
               'Speaker Display Rotation' 'FS19xx DSP R25 Match'; do
        reject "$when" "$ctl"
    done
    for amp in TopLeft TopRight BottomLeft BottomRight; do
        for ctl in 'Digital Volume' 'Amplifier Status' 'Gain Qualification Status' 'Feedback Converter Status'; do
            reject "$when" "$amp $ctl"
        done
    done
done
echo "One snapshot and $cases rejected observations passed."
