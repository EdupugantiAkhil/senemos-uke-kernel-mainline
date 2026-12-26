#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the exact monitor purge loop with a bounded simulated clock.
set -euo pipefail
src=$(realpath -e "$1/drivers/net/wireless/ath/ath11k")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
cat > purge.c <<'C'
#include <stdio.h>
#include <errno.h>
#include <assert.h>
struct ath11k_base { struct { int num_rxdma_per_pdev; } hw_params; };
static unsigned long ticks;
static int rounds, calls, full;
#define jiffies ticks
#define msecs_to_jiffies(x) (x)
#define time_before(a,b) ((long)((a)-(b))<0)
#define ath11k_warn(...) ((void)0)
C
grep -E '^#define DP_MON_(SERVICE_BUDGET|PURGE_TIMEOUT_MS) ' "$src/dp.h" >> purge.c
cat >> purge.c <<'C'
static int ath11k_dp_rx_process_mon_rings(struct ath11k_base *ab, int i,
                                         void *napi, int budget)
{
    assert(i == calls++ % ab->hw_params.num_rxdma_per_pdev);
    assert(!napi && budget == DP_MON_SERVICE_BUDGET);
    if (!i) { ticks++; rounds++; }
    return rounds <= full ? budget : 0;
}
C
sed -n '/^static int ath11k_dp_purge_mon_ring(/,/^}/p' "$src/dp_rx.c" >> purge.c
cat >> purge.c <<'C'
int main(void)
{
    for (int n = 1; n <= 2; ++n) {
        struct ath11k_base ab = {{n}};
        for (full = 0; full <= DP_MON_PURGE_TIMEOUT_MS; full++) {
            ticks = rounds = calls = 0;
            int result = ath11k_dp_purge_mon_ring(&ab);
            int timeout = full == DP_MON_PURGE_TIMEOUT_MS;
            if (result != (timeout ? -ETIMEDOUT : 0) ||
                rounds != full + !timeout || calls != n * rounds) {
                fprintf(stderr, "rings=%d full=%d rounds=%d result=%d\n",
                        n, full, rounds, result);
                return 1;
            }
        }
    }
    puts("PASS monitor purge including drain after saturation and real timeout");
}
C
cc -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all purge.c -o purge
./purge
