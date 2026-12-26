#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run a single test on a previously inspected and accepted Dev boot.
set -euo pipefail
[[ $# == 3 && $1 =~ ^7\.4\.[0-9]+-[1-9][0-9]*-(unstable|senemos-development)$ && $2 =~ ^[a-f0-9]{12}$ ]]
release=$1 boot=$2
[[ $EUID == 0 ]]
export LC_ALL=C
test "$(uname -m)" = aarch64
for id in xiaomi,uke qcom,sm7675; do grep -azFxq "$id" /proc/device-tree/compatible;done
test "$(uname -r)" = "$release"
test "$(sha256sum /proc/sys/kernel/random/boot_id|cut -c1-12)" = "$boot"
ukectl update status --json|jq -e '.kernel_approval.running_kernel_approved and .kernel_approval.accepted_kernel_verified and .kernel_approval.phase=="stable" and .current_slot==.next_boot_slot and .current_slot==.gpt_selected_slot and .issues==[]'
ukectl charge protection-status --json|jq -e '.fresh and .faults==0 and .reported_moisture==false and .wet_latched==false'
test -z "$(ls -A /sys/fs/pstore)"
test "$(systemctl is-system-running)" = running
test "$(cat /sys/class/power_supply/qcom-battmgr-bat/health)" = Good
test "$(cat /sys/class/power_supply/qcom-battmgr-bat/capacity)" -ge 35
awk '/^MemAvailable:/{ok=$2>=1400000}END{exit !ok}' /proc/meminfo
if pgrep -x 'dnf|dnf5|rpm|rpmdb|systemd-reboot' >/dev/null;then exit 1;fi
test ! -e /run/systemd/shutdown/scheduled
for t in /sys/class/thermal/thermal_zone*/type;do if grep -qE '^(gpu|cpu|camera)-' "$t";then temp=$(cat "${t%/*}/temp");test "$temp" -lt 75000;fi;done
ulimit -c 0
[[ $(cat /proc/sys/kernel/tainted) == 4 ]]
start=$(date +%s)
test_touch_irq() {
    local spi=/sys/bus/spi/devices/spi1.0
    local knob=/sys/module/nt36532_uke_touch/parameters/reuse_scan_page
    local mode stats now touch dma key count online i
    mode=$(<"$knob")
    [[ $mode == Y || $mode == N ]]
    online=$(</sys/devices/system/cpu/online)
    local -A prev=() cur=()
    local -a keys=(packets page_reuses messages errors io_errors recoveries checksum_retries spi_errors touch dma total)
    for i in 0 1; do
        if ((i)); then sleep 10; fi
        [[ $(<"$knob") == "$mode" && $(</sys/devices/system/cpu/online) == "$online" ]]
        grep -qx On /sys/class/drm/card*-DSI-*/dpms
        stats=$(<"$spi/input_stats")
        [[ " $stats " == *" ready=1 "* && " $stats " == *" irq_enabled=1 "* &&
           " $stats " == *" fault=0 "* && " $stats " == *" page_blocked=0 "* ]]
        read -r now _ </proc/uptime
        cur[time]=$now
        for key in packets page_reuses errors io_errors recoveries checksum_retries; do
            [[ " $stats " =~ " $key="([0-9]+)" " ]]
            cur[$key]=${BASH_REMATCH[1]}
        done
        cur[messages]=$(<"$spi/statistics/messages")
        cur[spi_errors]=$(<"$spi/statistics/errors")
        cur[total]=$(awk '$1=="intr" {print $2; exit}' /proc/stat)
        read -r touch dma < <(awk '
            $1=="CPU0" {cpus=NF}
            $NF=="spi1.0" || $NF=="gpi-dma" {
                for(i=2;i<=cpus+1;i++) count[$NF]+=$i
            }
            END {if(cpus && count["spi1.0"] && count["gpi-dma"])
                     printf "%.0f %.0f\n",count["spi1.0"],count["gpi-dma"]}' /proc/interrupts)
        cur[touch]=$touch
        cur[dma]=$dma
        if ((!i)); then
            for key in time "${keys[@]}"; do prev[$key]=${cur[$key]}; done
        fi
    done
    printf 'reuse_scan_page=%s\n' "$mode"
    for key in "${keys[@]}"; do
        [[ ${cur[$key]} =~ ^[0-9]+$ && ${prev[$key]} =~ ^[0-9]+$ ]]
        count=$((cur[$key]-prev[$key]))
        ((count >= 0))
        awk -v key="$key" -v n="$count" -v a="${prev[time]}" -v b="${cur[time]}" \
            'BEGIN {if(b<=a) exit 1; printf "%s delta=%d rate=%.2f/s\n",key,n,n/(b-a)}'
        case $key in
            errors|io_errors|recoveries|spi_errors) ((count == 0)) ;;
            packets|touch|dma|messages) ((count > 0)) ;;
            page_reuses) if [[ $mode == Y ]]; then ((count > 0)); else ((count == 0)); fi ;;
        esac
    done
    if [[ $mode == Y ]]; then
        ((2*(cur[messages]-prev[messages]) < 3*(cur[packets]-prev[packets]))) ||
            { echo 'Expected below 1.5 messages per accepted scan' >&2; return 1; }
        ((2*(cur[dma]-prev[dma]) < 3*(cur[touch]-prev[touch]))) ||
            { echo 'GPI interrupts still at or above 1.5 per touch IRQ. Check other GPI clients.' >&2; return 1; }
    fi
}
test_general() {
    local mod path
    grep -Eq '(^|,)landlock(,|$)' /sys/kernel/security/lsm
    grep -Eq '(^|,)selinux(,|$)' /sys/kernel/security/lsm
    test "$(cat /sys/fs/selinux/enforce)" = 1
    test "$(cat /proc/sys/net/mptcp/enabled)" = 1
    for mod in cifs isofs udf wacom sch_cake ipvlan vxlan usb_f_midi2 nls_utf8; do
        test -n "$(modinfo -F signer "$mod")"
        [[ $(modinfo -F vermagic "$mod") == "$release "* ]]
    done
    for path in /sys/class/devfreq/1d84000.ufshc /sys/class/devfreq/3d00000.qcom,kgsl-3d0; do
        test "$(cat "$path/timer")" = deferrable
    done
    test "$(cat /sys/module/ath11k/parameters/uke_mon_backoff)" = Y
    echo "PASS general interfaces and initial power settings"
}
test_appnodes() {
    local path raw maker name expected observed count=0
    local -a values
    local dmi=/sys/class/dmi/id fw=/sys/firmware/uke
    for path in ntsync udmabuf ublk-control ppp; do
        test -c "/dev/$path"
    done
    for name in ch341 pl2303 cdc_wdm cdc_mbim qmi_wwan usblp sr_mod usbmon \
                snd_usb_audio snd_seq_ump_client qaic vkms v4l2loopback uvcvideo; do
        test -n "$(modinfo -F signer "$name")"
        [[ $(modinfo -F vermagic "$name") == "$release "* ]]
    done
    test "$(cat "$fw/identity_status")" = valid
    for name in product_name product_sku product_family; do
        cmp "$fw/$name" "$dmi/$name"
    done
    cmp "$fw/product_vendor" "$dmi/sys_vendor"
    test "$(cat "$dmi/chassis_type")" = 30
    for path in /sys/bus/iio/devices/iio:device*/name; do
        name=$(cat "$path")
        [[ $name == uke-ssc-* ]] || continue
        test "$(cat "${path%/*}/label")" = "${name#uke-ssc-}"
        count=$((count+1))
    done
    ((count > 0))
    case $(cat "$fw/virtualization/gunyah_available") in
        1) test -c /dev/gunyah && test "$(stat -c %a /dev/gunyah)" = 600 || return 1 ;;
        0) test ! -e /dev/gunyah; echo "Gunyah unavailable" ;;
        *) return 1 ;;
    esac
    for path in /sys/devices/system/cpu/cpu[0-9]*/cache/index*; do
        for name in size coherency_line_size number_of_sets ways_of_associativity; do
            if [[ -e $path/$name ]]; then
                grep -Eq '^[1-9][0-9]*[KMG]?$' "$path/$name"
            else
                printf 'Unavailable %s/%s\n' "$path" "$name"
            fi
        done
    done
    # One privileged, profile-gated, read-only observation. Never log raw IDs.
    local -a files=(/sys/bus/auxiliary/devices/pmic_glink.power-supply.*/uke_oem_vendors_raw)
    (("${#files[@]}" == 1))
    raw=$(cat "${files[0]}")
    read -ra values <<<"$raw"
    [[ ${#values[@]} == 10 && ${values[0]} == 1 ]]
    case ${values[9]} in
        0) expected=BYD ;; 1) expected=COSLIGHT ;; 2) expected=SUNWODA ;;
        3) expected=NVT ;; 4) expected=SCUD ;; 5) expected=TWS ;; 7) expected=DESAY ;;
        *) echo "Unmapped battery pack" >&2; return 1 ;;
    esac
    maker=/sys/class/power_supply/qcom-battmgr-bat/manufacturer
    observed=$(cat "$maker")
    test "$observed" = "$expected"
    printf 'App interface checks passed, %d SSC labels\n' "$count"
}
after() {
    local alerts
    alerts=$(journalctl -b -k --since="@$start" -o cat --no-pager |
        awk 'tolower($0) ~ /context fault|unhandled fault|gpu fault|smmu.*fault|fatal error|bug:|watchdog.*lockup|failed|exception|timeout|timed out|gpu hang|stall|oops|underrun|xrun|kernel panic/ {n++} END {print n+0}')
    [[ $alerts == 0 ]] || { echo "Kernel alerts during test: $alerts" >&2; return 1; }
    [[ $(sha256sum /proc/sys/kernel/random/boot_id | cut -c1-12) == "$boot" ]]
    [[ $(cat /proc/sys/kernel/tainted) == 4 && -z $(ls -A /sys/fs/pstore) ]]
    [[ $(systemctl is-system-running) == running ]]
}
test_ssc() {
    local name stats f a b
    for name in /sys/bus/iio/devices/iio:device*/name; do
        grep -qx uke-ssc-accel "$name" || continue
        f=${name%/*}/ssc_stream_stats
        for i in 1 2; do
            stats=$(cat "$f")
            for key in ready=1 physical=1 active=1 malformed=0 raw_drops=0 raw_fault=0; do
                [[ " $stats " == *" $key "* ]]
            done
            [[ $stats =~ published=([0-9]+) ]]
            b=${BASH_REMATCH[1]}
            if [[ $i == 1 ]]; then a=$b; sleep 1; fi
        done
        (( b > a ))
        printf 'SSC published %d -> %d\n' "$a" "$b"
        return 0
    done
    return 1
}
test_display() {
    local state dp hub child
    [[ $(cat /sys/class/typec/port0/data_role) == *'[host]'* ]]
    [[ $(cat /sys/class/usb_role/*/role) == host ]]
    [[ -d /sys/class/typec/port0-partner ]]
    for dp in /sys/class/drm/card*-DP-1; do
        [[ $(cat "$dp/status") == connected && $(cat "$dp/enabled") == enabled ]]
        [[ $(cat "$dp/dpms") == On ]]
        state=${dp##*/card}
        state=/sys/kernel/debug/dri/${state%-DP-1}
        grep -E 'num_lanes|rate =|bpp =' "$state/DP-1/dp_debug"
        grep -E 'mode: "3840x2160": 60 ' "$state/state"
        grep -E 'mode: "3200x2136": 144 ' "$state/state"
    done
    for hub in /sys/bus/usb/devices/[0-9]*-[0-9]*; do
        [[ -f $hub/maxchild && $(cat "$hub/maxchild") -gt 0 ]] || continue
        [[ $(cat "$hub/authorized") == 1 ]]
        echo "Hub present at $(cat "$hub/speed") Mbit/s"
        for child in "$hub".[0-9]*; do
            [[ -e $child/authorized && $(cat "$child/authorized") == 1 ]] || continue
            echo "USB child enumerated at $(cat "$child/speed") Mbit/s"
            return 0
        done
    done
    echo 'No authorized USB child found' >&2
    return 1
}
export GST_REGISTRY_FORK=no MESA_SHADER_CACHE_DISABLE=true
check_factory() {
    # The codec-specific V4L2 elements have a read-only device property.
    gst-inspect-1.0 "$1" | awk -v node="$2" '
        /^  device +:/ {in_device=1; next}
        in_device && /String.*Default:/ {gsub(/"/, "", $NF); found=($NF==node); in_device=0}
        END {exit !found}'
}
run() {
    timeout -k 2 18 gst-launch-1.0 -m "$@" ! videoconvert ! video/x-raw,format=I420 ! \
        videoanalyse ! fakesink sync=false 2>&1 | awk -v interop="${interop:-0}" '
        /GstVideoAnalyse,.*luma-average=/ {
            sub(/^.*luma-average=\(double\)/, "")
            level = $1 + 0
            if (frames % 2 == 0 ? level < 0.13 : level > 0.84) ok++
            frames++
        }
        /GL_RENDERER: FD732/ {gpu=1}
        /uploader (Direct)?Dmabuf(External)? returned 1,/ {imports++}
        /ERROR|WARNING|CRITICAL/ {print substr($0, 1, 140); failed=1}
        /Got EOS/ {eos=1}
        END {
            printf "frames=%d expected_luma=%d eos=%d\n", frames, ok, eos
            if (interop) {
                printf "fd732=%d dma_buf_uploads=%d\n", gpu, imports
                if (!gpu || imports != 24) failed=1
            }
            exit !(eos && frames==24 && ok==24 && !failed)
        }'
    sleep 1
    after
}
case "$3" in
    general) test_general ;;
    touch-irq) test_touch_irq ;;
    appnodes) test_appnodes ;;
    ssc) test_ssc ;;
    display) test_display ;;
    media|interop)
        command -v fuser >/dev/null
        dec=$(grep -lx qcom-iris-decoder /sys/class/video4linux/video*/name);dec=/dev/$(basename "$(dirname "$dec")")
        enc=$(grep -lx qcom-iris-encoder /sys/class/video4linux/video*/name);enc=/dev/$(basename "$(dirname "$enc")")
        if fuser "$dec" "$enc" 2>/dev/null;then exit 1;fi
        echo "$enc -> $dec"
        check_factory v4l2h264enc "$enc"
        check_factory v4l2h264dec "$dec"
        if [[ $3 == interop ]]; then
            export GST_GL_PLATFORM=egl GST_GL_WINDOW=surfaceless GST_GL_API=gles2
            export GST_DEBUG_NO_COLOR=1 GST_DEBUG=glupload:6,glcontext:4
            interop=1 run videotestsrc pattern=blink num-buffers=24 ! \
                video/x-raw,format=NV12,width=1280,height=720,framerate=30/1 ! \
                v4l2h264enc ! h264parse ! v4l2h264dec capture-io-mode=dmabuf ! \
                'video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format=NV12' ! glupload ! \
                'video/x-raw(memory:GLMemory)' ! glcolorconvert ! \
                'video/x-raw(memory:GLMemory),format=RGBA' ! gldownload ! video/x-raw,format=RGBA
            echo DMA_BUF_PASS
            exit 0
        fi
        check_factory v4l2h265enc "$enc"
        check_factory v4l2h265dec "$dec"
        check_factory v4l2vp9dec "$dec"
        for codec in h264 h265;do
         echo "$codec"
         run videotestsrc pattern=blink num-buffers=24 ! video/x-raw,format=NV12,width=1280,height=720,framerate=30/1 ! "v4l2${codec}enc" ! "${codec}parse" ! "v4l2${codec}dec" ! video/x-raw,format=NV12
        done
        echo IRIS_PASS
        run videotestsrc pattern=blink num-buffers=24 ! video/x-raw,format=P010_10LE,width=1600,height=1068,framerate=60/1 ! v4l2h265enc ! 'video/x-h265,profile=main-10' ! h265parse ! v4l2h265dec ! video/x-raw,format=P010_10LE
        echo P010_PASS
        run videotestsrc pattern=blink num-buffers=24 ! video/x-raw,format=I420,width=640,height=480,framerate=30/1 ! vp9enc deadline=1 threads=2 ! vp9parse ! v4l2vp9dec ! video/x-raw,format=NV12
        echo VP9_PASS
        export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/freedreno_icd.aarch64.json
        timeout 8 vulkaninfo --summary 2>/dev/null | grep -Ei 'deviceName.*Adreno.*732'
        run videotestsrc pattern=blink num-buffers=24 ! video/x-raw,format=RGBA,width=1280,height=720 ! vulkanupload ! 'video/x-raw(memory:VulkanImage)' ! vulkancolorconvert ! 'video/x-raw(memory:VulkanImage),format=BGRA' ! vulkandownload ! video/x-raw,format=BGRA
        echo GPU_PASS
        ;;
    *) exit 2 ;;
esac
after
