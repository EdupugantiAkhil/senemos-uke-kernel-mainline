#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the SM7675 format and buffer callbacks without touching a device.
set -euo pipefail
ulimit -c 0
cam=$(realpath -e "$1/drivers/media/platform/qcom/camss")
here=$(dirname "$(realpath -e "$0")")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
{
    sed '/^#include/d' "$cam/camss-ife860-ubwc.h"
    sed -n '/^static inline bool camss_rdi860_packed_raw10(/,/^}/p' "$cam/camss-video.h"
} > "$tmp/layout.inc"
sed -n -e '/^#define CAMSS_FRAME_MIN_WIDTH/,/^#define IFE860_UBWC_MIN_HEIGHT/p' \
       -e '/^static u32 camss_ife860_nv12_pitch(/,/^}/p' \
       -e '/^static void video_fill_ife860_nv12(/,/^}/p' \
       -e '/^static int video_fill_ife860_ubwc(/,/^}/p' \
       -e '/^static int camss_ife860_prepare(/,/^}/p' \
       -e '/^static int __video_try_fmt(/,/^}/p' "$cam/camss-video.c" > "$tmp/pix.inc"
flags=(-fsanitize=undefined -fno-sanitize-recover=all)
if [[ ${CC:-gcc} == *clang* ]]; then flags+=(-fsanitize-trap=undefined); fi
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Werror -UNDEBUG "${flags[@]}" \
    -I"$tmp" "$here/pc-camss-pix.c" -o "$tmp/test"
"$tmp/test"

{
    sed -n '/^static void vfe_fault_line(/,/^}/p; /^int camss_ife_write_fault(/,/^}/p' "$cam/camss-vfe.c"
    sed -n '/^static void qcom_uke_smmu_notify_fault(/,/^}/p' "$1/drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c"
} > "$tmp/fault.inc"
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Werror -UNDEBUG "${flags[@]}" \
    -I"$tmp" "$here/pc-camss-fault.c" -o "$tmp/fault"
"$tmp/fault"
