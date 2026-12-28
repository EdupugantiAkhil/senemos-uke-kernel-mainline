#!/usr/bin/bash
# SPDX-License-Identifier: BSD-3-Clause-Clear
# Exercise the driver helpers and per-packet state transition on the PC.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
linux=${1:-$here/../../../linux}
src=$linux/drivers/net/wireless/ath/ath11k
if [[ ! -f $src/dp_rx.c || ! -f $linux/include/net/mac80211.h ]]; then
    echo 'Supply the matching Linux tree with KERNEL_SRC for the WCN6750 RX test.' >&2
    exit 2
fi
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
[[ $(grep -c '\.rx_desc_get_crypto_info =' "$src/hw.c") == 1 ]]
sed -n '/^const struct ath11k_hw_ops wcn6750_ops = {/,/^};/p' "$src/hw.c" |
    grep -q 'rx_desc_get_crypto_info = ath11k_hw_qcn9074_rx_desc_get_crypto_info,'
# Stop before decapsulation consumes the copied header. Run this block with
# reused status storage, just as ath11k_dp_rx_process_received_packets does.
sed -n '/^static void ath11k_dp_rx_h_mpdu(/,/^}/p' "$src/dp_rx.c" |
    sed -n '/rx_status->flag &= ~(/,/ath11k_dp_rx_h_csum_offload(/{
        /ath11k_dp_rx_h_csum_offload(/!p
    }' >"$tmp/receive.inc"
test -s "$tmp/receive.inc"
sed -n '/^#define RX_MPDU_START_INFO1[012]_/p
        /^struct rx_mpdu_start_qcn9074 {/,/^} __packed;/p' "$src/rx_desc.h" >"$tmp/start.h"
{
    sed -n '/^enum mac80211_rx_flags {/,/^};/p' "$linux/include/net/mac80211.h"
    sed -n '/^static bool ath11k_hw_qcn9074_rx_desc_get_crypto_info(/,/^}/p' "$src/hw.c"
    sed -n '/^static void ath11k_dp_rx_h_fill_group_iv(/,/^}/p' "$src/dp_rx.c"
} >"$tmp/driver.h"
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O1 -fsanitize=undefined \
    -fno-sanitize-recover=all -I"$tmp" -c "$here/group-rx.c" -o "$tmp/test.o"
# The kernel LLVM toolchain uses the host's sanitizer runtime.
gcc -fsanitize=undefined "$tmp/test.o" -o "$tmp/test"
"$tmp/test"
