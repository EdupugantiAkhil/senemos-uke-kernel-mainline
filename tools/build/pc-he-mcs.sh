#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Replay the HE advertisement and peer rate limit functions on a little-endian PC.
set -euo pipefail
ulimit -c 0
tree=$(realpath -e "${1:?kernel source tree required}")
mac=$tree/drivers/net/wireless/ath/ath11k/mac.c
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
cat > he.c <<'C'
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint16_t u16;
typedef uint32_t u32;
#define BIT(n) (1U << (n))
#define cpu_to_le16(v) (v)
#define fls(v) (32 - __builtin_clz((unsigned)(v)))
#define WARN_ON(v) assert(!(v))
#define fallthrough __attribute__((fallthrough))
struct ath11k { unsigned num_tx_chains, num_rx_chains, cfg_tx_chainmask, cfg_rx_chainmask; };
struct ath11k_pdev_cap { unsigned tx_chain_mask_shift; };
struct ieee80211_sta_he_cap {
    struct { u16 rx_mcs_80, tx_mcs_80, rx_mcs_160, tx_mcs_160, rx_mcs_80p80, tx_mcs_80p80; } he_mcs_nss_supp;
};
C
grep '^#define NL80211_HE_NSS_MAX' "$tree/include/uapi/linux/nl80211.h" >>he.c
sed -n '/^enum ieee80211_he_mcs_support {/,/^};/p' "$tree/include/linux/ieee80211-he.h" >>he.c
sed -n -e '/^static void ath11k_mac_set_hemcsmap(/,/^}/p' \
    -e '/^static int ath11k_mac_get_max_he_mcs_map(/,/^}/p' \
    -e '/^static u16 ath11k_peer_assoc_h_he_limit(/,/^}/p' "$mac" >>he.c
cat >>he.c <<'C'
int main(void)
{
    const unsigned masks[] = {0xff, 0x3ff, 0xfff, 0};
    struct ath11k_pdev_cap caps = {0};
    struct ieee80211_sta_he_cap he = {0};
    struct ath11k radio = {2,2,3,3};
    unsigned cases = 0;
    for (radio.cfg_tx_chainmask = 1; radio.cfg_tx_chainmask <= 3; radio.cfg_tx_chainmask++)
        for (radio.cfg_rx_chainmask = 1; radio.cfg_rx_chainmask <= 3; radio.cfg_rx_chainmask++) {
            ath11k_mac_set_hemcsmap(&radio, &caps, &he, 1);
            for (unsigned i=0; i<8; i++) {
                unsigned rx = (he.he_mcs_nss_supp.rx_mcs_160 >> (2*i)) & 3;
                unsigned tx = (he.he_mcs_nss_supp.tx_mcs_160 >> (2*i)) & 3;
                assert(rx == ((radio.cfg_rx_chainmask & BIT(i)) ? 2 : 3));
                assert(tx == ((radio.cfg_tx_chainmask & BIT(i)) ? 2 : 3));
            }
        }
    /* Exercise all possible two-stream maps and per-stream limits. */
    for (unsigned peer=0;peer<16;peer++)
        for (unsigned local=0;local<16;local++) {
            u16 limit[NL80211_HE_NSS_MAX] = {masks[local & 3], masks[local >> 2]};
            u16 value = ath11k_peer_assoc_h_he_limit(0xfff0 | peer, limit);
            assert((value & 0xfff0) == 0xfff0);
            for (unsigned i=0;i<2;i++) {
                unsigned allowed = masks[(peer >> (2*i)) & 3] & limit[i];
                assert(masks[(value >> (2*i)) & 3] == allowed);
            }
            cases++;
        }
    printf("PASS ath11k 160 MHz HE maps, 9 chain mask pairs and %u peer/limit combinations\n",cases);
}
C
gcc -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=undefined -fno-sanitize-recover=all -O2 he.c -o check
./check
