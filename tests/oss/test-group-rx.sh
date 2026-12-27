#!/usr/bin/bash
# SPDX-License-Identifier: BSD-3-Clause-Clear
# Exercise the two driver functions with synthetic receive descriptors on the PC.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=${1:-$here/../../../linux}/drivers/net/wireless/ath/ath11k
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
[[ $(grep -c '\.rx_desc_get_crypto_info =' "$src/hw.c") == 1 ]]
sed -n '/^const struct ath11k_hw_ops wcn6750_ops = {/,/^};/p' "$src/hw.c" |
    grep -q 'rx_desc_get_crypto_info = ath11k_hw_qcn9074_rx_desc_get_crypto_info,'
sed -n '/^static void ath11k_dp_rx_h_mpdu(/,/^}/p' "$src/dp_rx.c" >"$tmp/mpdu"
grep -A1 -F 'if (is_decrypted && fill_crypto_hdr && rxcb->is_first_msdu)' "$tmp/mpdu" |
    grep -q 'ath11k_dp_rx_h_fill_group_iv('
sed -n '/rx_status->flag &= ~(/,/);/p' "$tmp/mpdu" >"$tmp/reset"
for flag in PN_VALIDATED MIC_STRIPPED ICV_STRIPPED IV_STRIPPED; do
    grep -qw "RX_FLAG_$flag" "$tmp/reset"
done
sed -n '/^#define RX_MPDU_START_INFO1[012]_/p
        /^struct rx_mpdu_start_qcn9074 {/,/^} __packed;/p' "$src/rx_desc.h" >"$tmp/start.h"
{
    sed -n '/^static bool ath11k_hw_qcn9074_rx_desc_get_crypto_info(/,/^}/p' "$src/hw.c"
    sed -n '/^static void ath11k_dp_rx_h_fill_group_iv(/,/^}/p' "$src/dp_rx.c"
} >"$tmp/driver.h"
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O1 -fsanitize=undefined \
    -fno-sanitize-recover=all -I"$tmp" -c "$here/group-rx.c" -o "$tmp/test.o"
# The kernel LLVM toolchain uses the host's sanitizer runtime.
gcc -fsanitize=undefined "$tmp/test.o" -o "$tmp/test"
"$tmp/test"
