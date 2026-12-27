#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Host-only pixel comparator regression. No video devices or private samples.
set -euo pipefail
export LC_ALL=C
umask 077
ulimit -c 0
testfile=$(realpath "$(dirname "$0")/iris-roundtrip-live.sh")
work=$(mktemp -d)
trap 'find "$work" -xdev -depth -delete' EXIT
cd "$work"
(( $(df -B1 --output=avail . | tail -1)>67108864 ))
sample=(videoscale ! video/x-raw,format=NV12,width=192,height=108 ! filesink sync=false)
pace=()
case ${1-fhd} in
    fhd) caps=width=1920,height=1080,framerate=120/1; bitrate=4000000 ;;
    fhd60) caps=width=1920,height=1080,framerate=60/1; bitrate=4000000; pace=(identity sync=true ! identity name=admitted silent=false !) ;;
    uhd) caps=width=3840,height=2160,framerate=60/1; bitrate=18000000 ;;
    uhd60) caps=width=3840,height=2160,framerate=60/1; bitrate=18000000; pace=(identity sync=true ! identity name=admitted silent=false !) ;;
    *) exit 64 ;;
esac
GST_DEBUG=identity:7 GST_DEBUG_NO_COLOR=1 GST_DEBUG_FILE="$work/chain" \
timeout -k 3 45 gst-launch-1.0 --no-position videotestsrc pattern=ball motion=sweep \
    foreground-color=0xffffc020 background-color=0xff12192b num-buffers=120 \
    ! "video/x-raw,format=NV12,$caps" ! tee name=t \
    t. ! queue ! "${sample[@]}" location=ref \
    t. ! queue ! "${pace[@]}" videoconvert ! video/x-raw,format=I420 ! openh264enc bitrate="$bitrate" multi-thread=4 \
    ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! identity name=coded silent=false \
    ! filesink sync=false location=stream >log
test -s stream
if (( ${#pace[@]} )); then
    # Ignore repeated console notifications and use one streaming-thread
    # trace record per access unit. EOS is verified independently.
    echo 'GstIdentity:coded: last-message = chain' >>log
    "$testfile" --check-pts chain log
    for failure in duplicate gap corrupt missing extra wall empty input eos; do
        cp log console
        case $failure in
            duplicate) sed '/<coded>/s/pts: 0:00:00\.016666666/pts: 0:00:00.000000000/' chain >bad ;;
            gap) sed '/<coded>/s/pts: 0:00:00\.016666666/pts: 0:00:00.017666666/' chain >bad ;;
            corrupt) sed 's/pts: /broken: /' chain >bad ;;
            missing) sed '0,/<coded> chain/{/<coded> chain/d;}' chain >bad ;;
            extra) sed '0,/<coded> chain/{/<coded> chain/p;}' chain >bad ;;
            wall) sed '/<coded>/s/^[^ ]*/0:00:00.000000000/' chain >bad ;;
            empty) sed 's/[(][0-9]* bytes,/(0 bytes,/' chain >bad ;;
            input) sed '/<admitted>/d' chain >bad ;;
            eos) cp chain bad; sed '/^Got EOS from element /d' log >console ;;
        esac
        if "$testfile" --check-pts bad console; then
            echo "Unexpected success for $failure"
            exit 1
        fi
        echo "Rejected $failure"
    done
    # Preserve 60 Hz PTS and synthesize strictly 40 fps on both paths.
    awk '$7=="chain" {
        input=($6 ~ /:<admitted>$/)
        us=25000*count[input]++ + (input ? 0 : 5000)
        $1=sprintf("0:00:%02d.%06d000",int(us/1000000),us%1000000)
        print
    }' chain >slow
    "$testfile" --check-pts slow log | grep -F 'pts_hz=60 output_fps=40.000 max_gap_ms=25.000 max_path_ms=5.000'
fi
timeout -k 3 45 gst-launch-1.0 -q filesrc location=stream ! h264parse ! openh264dec \
    ! videoconvert ! "video/x-raw,format=NV12,${caps%,framerate=*}" ! "${sample[@]}" location=out
"$testfile" --compare ref ref
"$testfile" --compare ref out
frame=$((192*108*3/2))
for mode in short flat delay chroma; do
    case "$mode" in
        short) head -c -1 out >bad ;;
        flat) truncate -s 0 bad; truncate -s "$((120*frame))" bad ;;
        delay) (tail -c "$frame" out; head -c "-$frame" out) >bad ;;
        chroma)
            cp out bad
            dd if=/dev/zero of=bad bs=1 count=$((frame/3)) seek=$((frame*2/3)) conv=notrunc status=none
            ;;
    esac
    if "$testfile" --compare ref bad; then
        echo "Unexpected success for $mode" >&2
        exit 1
    fi
    echo "Rejected $mode"
done
