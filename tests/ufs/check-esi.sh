#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# PC-only. The second argument, if supplied, is a private merged OEM FDT.
set -euo pipefail
ulimit -c 0
tree=$(realpath -e "${1:?kernel source tree required}")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
src=$tree/drivers/ufs/host
fdt=$tree/scripts/dtc/libfdt
abl=$tree/arch/arm64/kernel
grep -Fq 'if (!uke_ufs_has_esi(output)) {' "$abl/uke-abl.c"
sed -n '/^static int UKE_INIT uke_ufs_provider_ready(/,/^}/p; /^static int UKE_INIT uke_ufs_has_esi(/,/^}/p' \
    "$abl/uke-ufs.h" > "$tmp/admit.h"
sed -n '/^static int UKE_INIT uke_delete_optional(/,/^}/p' "$abl/uke-abl.c" >> "$tmp/admit.h"
sed -n '/^static int UKE_INIT uke_scope_smmu_clients(/,/^}/p' "$abl/uke-abl.c" >> "$tmp/admit.h"
grep '^#define MAX_ESI_VEC' "$src/ufs-qcom.h" > "$tmp/setup.h"
sed -n '/^static int ufs_qcom_config_esi(/,/^}/p' "$src/ufs-qcom.c" >> "$tmp/setup.h"
for opt in 0 2; do
    gcc -std=gnu11 -Wall -Wextra -Werror -O"$opt" -fsanitize=undefined -fno-sanitize-recover=all \
        -I"$tmp" -I"$fdt" "$(dirname "$0")/esi.c" "$fdt"/{fdt,fdt_ro,fdt_rw,fdt_wip,fdt_check,fdt_sw,fdt_empty_tree}.c -o "$tmp/check"
    "$tmp/check" "${@:2}"
done
