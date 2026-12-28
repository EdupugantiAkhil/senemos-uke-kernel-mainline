#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
config=${1:?Pass the final 7.4 configuration}
fragment="$here/../../../configs/features/uke-appnodes.config"
awk '
FNR==NR && /^CONFIG_/ { split($0, a, "="); want[a[1]]=$0; next }
FNR!=NR {
    key=$1
    if (key=="#") key=$2
    sub(/=.*/, "", key)
    if (key in want) {
        if (found[key]++ || $0 != want[key]) {
            print "Unexpected value for", key, $0 > "/dev/stderr"
            bad=1
        }
    }
}
END {
    for (key in want) if (!(key in found)) {
        print "Missing", key > "/dev/stderr"
        bad=1
    }
    exit bad || length(want)==0
}' "$fragment" "$config"
for opt in DMI DMIID GUNYAH GUNYAH_IRQFD GUNYAH_IOEVENTFD QCOM_UKE_ABL_DT MODULE_SIG_FORCE; do
    grep -Fxq "CONFIG_$opt=y" "$config" || { echo "Missing $opt" >&2; exit 1; }
done
for opt in DRM_MSM QCOM_FASTRPC USB_VIDEO_CLASS SND_UMP SND_SEQ_UMP_CLIENT IIO_UKE_SSC BATTERY_QCOM_BATTMGR; do
    grep -Exq "CONFIG_$opt=[ym]" "$config" || { echo "Missing $opt" >&2; exit 1; }
done
echo "PASS application interface configuration"
