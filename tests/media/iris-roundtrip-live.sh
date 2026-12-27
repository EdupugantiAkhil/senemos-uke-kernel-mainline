#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Synthetic inputs only. Keep pixel comparisons separate from rate tests.
set -euo pipefail
export LC_ALL=C
umask 077
ulimit -c 0
ulimit -f 8192
frames=120
size=$((192*108*3/2))
# Count buffers on the streaming thread. Console property notifications
# can repeat a value or miss a change. Keep the source clock, media PTS
# and measured arrival at the parser output separate.
check_pts() {
    [[ -s $1 && -s $2 && $(grep -c '^Got EOS from element ' "$2") == 1 ]] || return 1
    awk -v frames="$frames" '
        function ns(value, t) {
            if (value !~ /^[0-9]+:[0-5][0-9]:[0-5][0-9][.][0-9]{9}$/) {bad=1; exit}
            split(value,t,/[:.]/)
            return ((t[1]*60+t[2])*60+t[3])*1000000000+t[4]
        }
        $4=="TRACE" && $5=="identity" && $7=="chain" && $6 ~ /:<(admitted|coded)>$/ {
            src=($6 ~ /:<admitted>$/)
            if ($9 != (src ? "(admitted:sink)" : "(coded:sink)") ||
                $10 !~ /^\([1-9][0-9]*$/ || $11!="bytes," ||
                !match($0,/pts: [0-9]+:[0-5][0-9]:[0-5][0-9][.][0-9]{9},/)) {bad=1; exit}
            pts=ns(substr($0,RSTART+5,RLENGTH-6))
            wall=ns($1)
            i=++count[src]
            if (i==1) {first[src]=pts; start[src]=wall}
            # V4L2 rounds PTS to microseconds. Check cumulative error.
            error=(pts-first[src])*60-(i-1)*1000000000
            if (error>60000 || error< -60000 || (i>1 && wall<=last[src])) {bad=1; exit}
            if (src) {
                input[i]=wall
            } else {
                if (!(i in input) || wall<input[i]) {bad=1; exit}
                if (wall-input[i]>peak) peak=wall-input[i]
                if (i>1 && wall-last[src]>gap) gap=wall-last[src]
            }
            last[src]=wall
        }
        END {
            if (bad || count[0]!=frames || count[1]!=frames) exit 1
            span=last[0]-start[0]
            printf "coded_frames=%d pts_hz=60 output_fps=%.3f max_gap_ms=%.3f max_path_ms=%.3f run_ms=%.3f\n",
                frames,(frames-1)*1e9/span,gap/1e6,peak/1e6,(last[0]-start[1])/1e6
        }' "$1"
}
run_encoder() {
    if (( ${#tally[@]} )); then
        GST_DEBUG=identity:7 GST_DEBUG_NO_COLOR=1 GST_DEBUG_FILE="$work/chain" "$@"
    else
        "$@"
    fi
}
check_frames() {
    [[ $(stat -c %s "$1") == $((frames*size)) && $(stat -c %s "$2") == $((frames*size)) ]] || return 1
    # Compare luma and chroma and follow the bright moving ball in presentation order.
    # Both NV12 planes have 192-byte stride. Luma occupies the first 108 rows.
    paste <(od -v -An -tu1 -w16 "$1") <(od -v -An -tu1 -w16 "$2") |
        awk -v frames="$frames" -v size="$size" '
        NF!=32 {bad=1; exit}
        {
            for(i=1;i<=16;i++) {
                a=$i; b=$(i+16); d=a-b
                if(p<192*108) {
                    err+=d*d
                    x=p%192; y=int(p/192)
                    if(a>80) {ax+=x; ay+=y; ac++}
                    if(b>80) {bx+=x; by+=y; bc++}
                } else {
                    uv+=d*d
                    if(a<112 || a>144) color++
                }
                p++
            }
            if(p==size) {
                n++
                if(ac<3 || bc<3 || !color) {bad=1; exit}
                ax/=ac; ay/=ac; bx/=bc; by/=bc
                delta=sqrt((ax-bx)^2+(ay-by)^2)
                if(delta>peak) peak=delta
                if(n>1 && (ax-px)^2+(ay-py)^2>=0.25) moves++
                px=ax; py=ay
                if(err>worst) worst=err
                if(uv>uvworst) uvworst=uv
                p=err=uv=color=ac=bc=ax=ay=bx=by=0
            }
        }
        END {
            minpsnr=worst?10*log(255*255*192*108/worst)/log(10):999
            uvpsnr=uvworst?10*log(255*255*192*54/uvworst)/log(10):999
            printf "frames=%d moving_steps=%d max_center_error_px=%.3f min_luma_psnr_db=%.2f min_chroma_psnr_db=%.2f\n", n,moves,peak,minpsnr,uvpsnr
            if(bad || n!=frames || p || moves<frames*0.8 || peak>1.5 || minpsnr<35 || uvpsnr<30) exit 1
        }'
}
find_factory() {
    local role=$1 suffix=$2 codec=$3 path name dev candidate
    local -a nodes=()
    for path in /sys/class/video4linux/video*/name; do
        [[ -r $path && $(<"$path") == "qcom-iris-$role" ]] || continue
        name=${path%/name}
        nodes+=("/dev/${name##*/}")
    done
    [[ ${#nodes[@]} == 1 ]] || return 1
    dev=${nodes[0]}
    [[ $dev =~ ^/dev/video[0-9]+$ && -c $dev && -w $dev && -r $dev ]] || return 1
    if fuser -s "$dev"; then return 1; fi
    for candidate in "v4l2$codec$suffix" "v4l2${dev##*/}$codec$suffix"; do
        if gst-inspect-1.0 "$candidate" 2>/dev/null |
            awk -v dev="$dev" '$1=="device" && $2==":" {p=1;next}
                p && $1=="String." {found=($3=="\"" dev "\"");p=0}
                END {exit !found}'; then
            echo "$candidate"
            return 0
        fi
    done
    return 1
}
if [[ ${1:-} == --compare && $# == 3 ]]; then
    check_frames "$2" "$3"
    exit
fi
if [[ ${1:-} == --check-pts && $# == 3 ]]; then
    check_pts "$2" "$3"
    exit
fi
[[ $# -ge 1 && $# -le 3 && $1 == "$(uname -r)" && $EUID != 0 ]] || exit 64
mode=${2-fhd}
codecs=(h264 h265)
if [[ $# == 3 ]]; then
    [[ $3 == h264 || $3 == h265 ]] || exit 64
    codecs=("$3")
fi
pace=()
options=()
tally=()
verbosity=-q
case $mode in
    fhd60|uhd60)
        pace=(identity sync=true ! identity name=admitted silent=false !)
        options=(output-io-mode=dmabuf capture-io-mode=dmabuf)
        tally=(identity name=coded silent=false !)
        verbosity=--no-position ;;
esac
case $mode in
    fhd) geometry=width=1920,height=1080; rate=120 ;;
    fhd60) geometry=width=1920,height=1080; rate=60 ;;
    uhd|uhd60) geometry=width=3840,height=2160; rate=60 ;;
    *) exit 64 ;;
esac
grep -Fxqz xiaomi,uke /proc/device-tree/compatible
grep -Fxqz qcom,sm7675 /proc/device-tree/compatible
command -v fuser >/dev/null
work=$(mktemp -d "/run/user/$EUID/uke-iris-pixels.XXXXXXXX")
trap 'find "$work" -xdev -depth -delete' EXIT
(( $(df -B1 --output=avail "$work" | tail -1)>134217728 ))
(( $(awk '/MemAvailable:/ {print $2}' /proc/meminfo)>1048576 ))
branch=(queue max-size-buffers=4 max-size-bytes=0 max-size-time=0)
sample=(videoscale ! video/x-raw,format=NV12,width=192,height=108 ! filesink sync=false)
for codec in "${codecs[@]}"; do
    enc=$(find_factory encoder enc "$codec")
    dec=$(find_factory decoder dec "$codec")
    echo "$codec $enc $dec $geometry rate=$rate"
    source=(videotestsrc pattern=ball motion=sweep foreground-color=0xffffc020 background-color=0xff12192b
        num-buffers="$frames" ! "video/x-raw,format=NV12,$geometry,framerate=$rate/1" ! tee name=t
        t. ! "${branch[@]}" ! "${sample[@]}" location="$work/ref" t. ! "${branch[@]}")
    output=("$dec" ! "video/x-raw,format=NV12,$geometry" ! "${sample[@]}" location="$work/out")
    if [[ $mode == fhd* ]]; then
        run_encoder timeout -k 3 30 gst-launch-1.0 "$verbosity" "${source[@]}" ! "${pace[@]}" \
            "$enc" "${options[@]}" ! "${codec}parse" ! "${tally[@]}" "${output[@]}" >"$work/log"
    else
        # A 3840x2160 pair at 60 fps exceeds the shared SM7675 macroblock budget.
        # Finish encoding and release the session before opening the decoder.
        (( $(awk '/MemAvailable:/ {print $2}' /proc/meminfo)>2097152 ))
        (( $(df -B1 --output=avail "$work" | tail -1)>268435456 ))
        run_encoder timeout -k 3 40 gst-launch-1.0 "$verbosity" "${source[@]}" ! "${pace[@]}" "$enc" "${options[@]}" \
            extra-controls='controls,video_bitrate=(int)18000000,video_peak_bitrate=(int)28000000,video_b_frames=(int)0' \
            ! "${codec}parse" ! "video/x-$codec,stream-format=byte-stream,alignment=au" \
            ! "${tally[@]}" filesink sync=false location="$work/stream" >"$work/log"
        [[ -s $work/stream && $(find_factory decoder dec "$codec") == "$dec" ]]
        timeout -k 3 40 gst-launch-1.0 -q filesrc location="$work/stream" ! "${codec}parse" ! "${output[@]}"
    fi
    if (( ${#tally[@]} )); then
        check_pts "$work/chain" "$work/log"
        grep '^Execution ended after ' "$work/log"
    fi
    check_frames "$work/ref" "$work/out"
done
