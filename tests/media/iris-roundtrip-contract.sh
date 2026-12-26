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
case ${1-fhd} in
    fhd) caps=width=1920,height=1080,framerate=120/1; bitrate=4000000 ;;
    uhd) caps=width=3840,height=2160,framerate=60/1; bitrate=18000000 ;;
    *) exit 64 ;;
esac
timeout -k 3 45 gst-launch-1.0 -q videotestsrc pattern=ball motion=sweep \
    foreground-color=0xffffc020 background-color=0xff12192b num-buffers=120 \
    ! "video/x-raw,format=NV12,$caps" ! tee name=t \
    t. ! queue ! "${sample[@]}" location=ref \
    t. ! queue ! videoconvert ! video/x-raw,format=I420 ! openh264enc bitrate="$bitrate" multi-thread=4 \
    ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! filesink sync=false location=stream
test -s stream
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
