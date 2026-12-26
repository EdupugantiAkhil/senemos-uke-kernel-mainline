#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(dirname "$(realpath "$0")")
source_dir=${1:?Pass the prepared Linux tree}/drivers/net/wireless/ath/ath11k
scratch=$(mktemp -d)
trap 'unlink "$scratch/test" 2>/dev/null || true; unlink "$scratch/driver.inc"; unlink "$scratch/types.inc"; rmdir "$scratch"' EXIT
export TMPDIR="$scratch"
sed -n '/^struct ath11k_cqm {/,/^};/p' "$source_dir/core.h" > "$scratch/types.inc"
{
 sed -n '/^enum wmi_tlv_tag {/,/^};/p' "$source_dir/wmi.h"
 sed -n '/^#define ATH11K_NAN_VERSION/,/^static bool ath11k_nan_ready(/{ /^static bool ath11k_nan_ready(/!p; }' "$source_dir/nan.c"
 sed -n '/^enum ath11k_nan_message {/,/^};/p; /^static bool ath11k_nan_valid_name(/,/^}/p; /^static bool ath11k_nan_valid_service(/,/^}/p; /^static bool ath11k_nan_valid_enable(/,/^}/p; /^static bool ath11k_nan_valid_match(/,/^}/p; /^static void ath11k_nan_receive(/,/^}/p' "$source_dir/nan.c"
 sed -n '/^static void ath11k_nan_discovery_event(.*)$/,/^}/p' "$source_dir/nan.c"
 sed -n '/^static bool ath11k_mac_roam_scan(/,/^}/p' "$source_dir/mac.c"
} > "$scratch/driver.inc"
for compiler in gcc clang; do
 command -v "$compiler" >/dev/null || continue
 "$compiler" -std=gnu11 -O2 -Wall -Wextra -Werror -I"$scratch" "$here/test.c" -o "$scratch/test"
 "$scratch/test"
 extra=(); if [[ "$compiler" == clang ]]; then extra=(-fno-sanitize-link-runtime -lasan -lubsan); fi
 "$compiler" -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all "${extra[@]}" -I"$scratch" "$here/test.c" -o "$scratch/test"
 "$scratch/test"
done
