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
# Use the actual encoder's padded geometry, caps and plane-size calculations.
iris=$(realpath -e "$cam/../iris")
{
    sed -n '/^#define PIXELS_4K/p; /^#define [YU].*_ALIGN/p; /^#define META_/p
            /^static u32 iris_yuv_buffer_size_qc08c(/,/^}/p
            /^u32 iris_yuv_buffer_size_qc10c(/,/^}/p' "$iris/iris_buffer.c"
    sed -n '/^#define IRIS_ENC_RAW_.*_ALIGN/p' "$iris/iris_venc.h"
    sed -n '/^#define NUM_MBS_PER_FRAME/,+1p' "$iris/iris_utils.h"
    sed -n '/^bool iris_fmt_is_10bit(/,/^}/p' "$iris/iris_utils.c"
    sed -n '/^#define SM7675_CAPS(/,/^}/p; /platform_inst_caps sm7675_.*_enc_caps =/,+1p' "$iris/iris_platform_sm7675.h"
    sed -n '/^int iris_venc_raw_geometry(/,/^}/p' "$iris/iris_venc.c"
} > "$tmp/iris.inc"
flags=(-fsanitize=undefined -fno-sanitize-recover=all)
if [[ ${CC:-gcc} == *clang* ]]; then flags+=(-fsanitize-trap=undefined); fi
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Werror -UNDEBUG "${flags[@]}" \
    -I"$tmp" "$here/pc-camss-pix.c" -o "$tmp/test"
"$tmp/test"

{
    sed -n '/^static bool vfe_780_output_is_ubwc(/,/^}/p; /^int vfe_780_pix_consumed(/,/^}/p' "$cam/camss-vfe-780.c"
    sed -n '/^#define VFE_BUS_UBWC_STATIC_CTRL/,/^#define VFE_BUS_WM_FULL_ADDR_CFG/{ /ADDR_STATUS_0/!p; }
            /^static void vfe_output_start_pix(/,/^}/p' "$cam/camss-vfe-780.c"
    sed -n '/^static void vfe_fault_line(/,/^}/p; /^int camss_ife_write_fault(/,/^}/p' "$cam/camss-vfe.c"
    smmu="$1/drivers/iommu/arm/arm-smmu"
    if grep -q '^bool qcom_uke_eva_faulted(' "$smmu/arm-smmu-qcom.c"; then
        sed -n '/^#define UKE_EVA_SID /p' "$smmu/uke-eva-smmu.c"
        sed -n '/^static bool uke_eva_dma_faulted;/,/^}/p' "$smmu/arm-smmu-qcom.c"
    fi
    sed -n '/^static void qcom_uke_smmu_notify_fault(/,/^}/p' "$smmu/arm-smmu-qcom.c"
} > "$tmp/fault.inc"
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Werror -UNDEBUG "${flags[@]}" \
    -I"$tmp" "$here/pc-camss-fault.c" -o "$tmp/fault"
"$tmp/fault"

sensor="$1/drivers/media/i2c/ov13b10.c"
{
    sed -n '/^static inline void ov_camera_interval(/,/^#endif/{ /^#endif/!p; }' "${sensor%/*}/ov-camera-frame-interval.h"
    sed -n -E '/^static const struct ov13b10_mode supported_[24]_lanes_modes/,/^};/s/^.*\.regs = ([[:alnum:]_]+),/static const u8 \1[1] = {0};/p' "$sensor" | sort -u
    sed -n '/^#define OV13B10_.*VTS/p; /^#define OV13B10_LINK_FREQ_.*MHZ/p
            /^static u64 link_freq_to_pixel_rate(/,/^}/p
            /^static const s64 link_freq_menu_items/,/^};/p
            /^static const struct ov13b10_mode supported_[24]_lanes_modes/,/^};/p
            /^static u32 ov13b10_default_vts(/,/^}/p
            /^static int ov13b10_enum_frame_interval(/,/^}/p' "$sensor"
    sed -n '/^static const struct {$/,/^} ov13b10_crops.*=/p
            /^} ov13b10_crops.*=/,/^};/{ /^} ov13b10_crops.*=/!p; }
            /^static const struct v4l2_rect \*ov13b10_find_crop(/,/^}/p
            /^static void ov13b10_update_pad_format(/,/^}/p
            /^static int ov13b10_[gp][eu]t_readout(/,/^}/p' "$sensor"
    sed -n '/^static u32 ov08d10_get_format_code(/,/^}/p
            /^static void ov08d10_update_pad_format(/,/^}/p
            /^static int ov08d10_[gp][eu]t_readout(/,/^}/p' "${sensor%/*}/ov08d10.c"
} > "$tmp/sensor.inc"
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Werror -UNDEBUG "${flags[@]}" \
    -I"$tmp" "$here/pc-ov13b10-timing.c" -o "$tmp/timing"
"$tmp/timing"
# Exercise the production EEPROM decoders, profile validation, mesh and DMI encoder.
{
    sed '/^#include/d' "$cam"/{camss-uke-calibration,camss-ife860-lsc,camss-ife860-lsc-mesh}.h
    sed -n '/^#define UKE_LSC_DATA_OFFSET/,/^static_assert/p; /^static bool record_valid(/,/^}/p
            /^static int decode_lsc(/,/^}/p; /^static int decode_wb(/,/^}/p' "$cam/camss-uke-calibration.c"
    sed '/^#include/d' "$cam"/camss-ife860-lsc{,-mesh}.c
    sed -n '/^#define IFE860_LSC_FRONT_PROFILE/,/^static int lsc_validate_profile(/p
            /^static int lsc_validate_profile(/,/^}/ { /^static int lsc_validate_profile(/!p; }
            /^static struct lsc_selection lsc_find_span(/,$p' "$cam/camss-ife860-lsc-profile.c"
} > "$tmp/calibration.inc"
"${CC:-gcc}" -std=gnu2x -O2 -Wall -Werror -UNDEBUG "${flags[@]}" \
    -I"$tmp" "$here/pc-camss-calibration.c" -o "$tmp/calibration"
"$tmp/calibration"
