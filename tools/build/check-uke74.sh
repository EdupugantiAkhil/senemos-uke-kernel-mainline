#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Check the resolved Uke 7.4 profile before compiling and the installed
# module tree before making an initramfs. A seed alone misses Kconfig changes.
set -euo pipefail
src=${1:?Linux tree}
config=${2:?resolved configuration}
failed=0
while read -r option; do
    grep -Fxq -- "$option" "$config" || { echo "Missing $option" >&2; failed=1; }
done <<'CONFIG'
CONFIG_ANDROID_USB_CONFIGFS_F_ACC=y
CONFIG_ANDROID_USB_CONFIGFS_UEVENT=y
CONFIG_DM_BOW=m
CONFIG_DM_USER=m
CONFIG_FUSE_BPF=y
CONFIG_GCMA=y
CONFIG_LRU_GEN_ENABLED=y
CONFIG_NETFILTER_XT_MATCH_QUOTA2=m
CONFIG_NETFILTER_XT_TARGET_IDLETIMER=m
CONFIG_PAGE_EXTENSION=y
CONFIG_PAGE_PINNER=y
CONFIG_PM_QOS_CPU_SYSTEM_WAKEUP=y
CONFIG_PM_USERSPACE_AUTOSLEEP=y
CONFIG_SCHED_PROXY_EXEC=y
CONFIG_USB_F_ACCESSORY=m
CONFIG_ZRAM_ANDROID_IOCTL=y
CONFIG_ZRAM_TRACK_ENTRY_ACTIME=y
CONFIG_ZRAM_WRITEBACK=y
CONFIG_VIDEO_QCOM_SM7675_EVA=m
CONFIG_SND_SOC_FS19XX=m
CONFIG_SND_SOC_FS19XX_UKE_UNIT_CAL=y
CONFIG_SND_SOC_FS19XX_UKE_VI_DIAGNOSTIC=y
CONFIG
grep -qw UKE_EVA_ESTIMATE_MOTION "$src/include/uapi/linux/uke-eva.h"
grep -qw UKE_EVA_ESTIMATE_MOTION "$src/drivers/media/platform/qcom/sm7675-eva-platform.c"
grep -qw speaker_restart "$src/sound/soc/qcom/qdsp6/uke-fs19xx-unit-cal.h"
test -s "$src/include/sound/uke-fs19xx-guard.h"
if [[ $# == 3 ]]; then
    while read -r module; do
        [[ -s $3/$module && ! -L $3/$module ]] || { echo "Missing $module" >&2; failed=1; }
    done <<'MODULES'
kernel/drivers/md/dm-bow.ko
kernel/drivers/md/dm-user.ko
kernel/drivers/usb/gadget/function/usb_f_accessory.ko
kernel/net/netfilter/xt_IDLETIMER.ko
kernel/net/netfilter/xt_quota2.ko
kernel/drivers/media/platform/qcom/sm7675-eva.ko
kernel/sound/soc/codecs/snd-soc-fs19xx.ko
MODULES
fi
exit "$failed"
