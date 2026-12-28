#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
umask 077
[[ $# == 3 ]] || { echo "Usage: $0 LINUX_TREE ARM64_SEED NEW_CONFIG" >&2; exit 2; }
tree=$(realpath -e "$1")
seed=$(realpath -e "$2")
repo=$(cd "$(dirname "$0")/../.." && pwd)
[[ -f $seed && ! -e $3 && ! -L $3 && -f $tree/drivers/media/v4l2loopback/Kconfig ]]
work=$(mktemp -d -- "$(dirname "$3")/.uke-appnodes.XXXXXXXX")
trap 'find "$work" -xdev -depth -delete' EXIT
bash "$tree/scripts/kconfig/merge_config.sh" -m -O "$work" "$seed" \
    "$repo/kernel/configs/features/uke-appnodes.config" \
    "$repo/kernel/configs/features/uke-general.config"
make -s -C "$tree" O="$(realpath -e "$work")" ARCH=arm64 LLVM=1 LLVM_IAS=1 olddefconfig
bash "$repo/kernel/patches/validation/linux-7.4/check-appnodes.sh" "$work/.config"
bash "$repo/kernel/patches/validation/linux-7.4/check-general.sh" "$work/.config"
ln -T -- "$work/.config" "$3"
