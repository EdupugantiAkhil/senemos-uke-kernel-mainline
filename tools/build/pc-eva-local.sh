#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Host only. No camera images, firmware access or hardware are needed.
set -euo pipefail
ulimit -c 0
tree=$(realpath -e "$1")
media=$tree/drivers/media/platform/qcom
here=$(dirname "$(realpath -e "$0")")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
sed -n '/^struct eva_fw_mapping {/,/^};/p; /^static const struct eva_fw_mapping eva_fw_mappings/,/^};/p' "$media/uke-eva-dma.c" >mappings.inc
sed -n '/^static int eva_dma_local_ipc(/,/^}/p; /^static int eva_dma_map_firmware(/,/^}/p; /^static int eva_dma_unmap_firmware(/,/^}/p; /^int uke_eva_dma_release(/,/^}/p' "$media/uke-eva-dma.c" >driver.inc
for cc in gcc clang; do
    "$cc" -std=gnu11 -O2 -Wall -Werror -I. -fsanitize=undefined -fno-sanitize-recover=all \
        -c "$here/pc-eva-local.c" -o test.o
    gcc -fsanitize=undefined test.o -o test
    ./test
done
