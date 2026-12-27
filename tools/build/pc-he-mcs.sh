#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Replay the HE advertisement, peer limits and PHY rate on a little-endian PC.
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
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define WARN_ON_ONCE(v) (v)
#define WARN(v, ...) assert(!(v))
#define do_div(n, base) ((n) /= (base))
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
sed -n -e '/^enum nl80211_he_gi {/,/^};/p' -e '/^enum nl80211_he_ru_alloc {/,/^};/p' \
    "$tree/include/uapi/linux/nl80211.h" >>he.c
sed -n -e '/^enum rate_info_bw {/,/^};/p' -e '/^struct rate_info {/,/^};/p' \
    "$tree/include/net/cfg80211.h" >>he.c
sed -n '/^static u32 cfg80211_calculate_bitrate_he(/,/^}/p' "$tree/net/wireless/util.c" >>he.c
sed -n -e '/^static void ath11k_mac_set_hemcsmap(/,/^}/p' \
    -e '/^static int ath11k_mac_get_max_he_mcs_map(/,/^}/p' \
    -e '/^static u16 ath11k_peer_assoc_h_he_limit(/,/^}/p' "$mac" >>he.c
cat >>he.c <<'C'
static void check_rates(void)
{
    /* 100 kbit/s units, two streams at 160 MHz. Columns are MCS 7 to 11. */
    const u32 rates[][5] = {
        {14413, 17296, 19215, 21613, 24019},
        {13612, 16335, 18148, 20412, 22685},
        {12251, 14702, 16333, 18371, 20416},
    };
    struct rate_info rate = {.bw = RATE_INFO_BW_160, .nss = 2};
    for (unsigned gi = 0; gi < 3; gi++) {
        rate.he_gi = gi;
        for (unsigned mcs = 7; mcs <= 11; mcs++) {
            rate.mcs = mcs;
            assert(cfg80211_calculate_bitrate_he(&rate) == rates[gi][mcs - 7]);
        }
    }
    rate.he_gi = NL80211_RATE_INFO_HE_GI_0_8;
    rate.bw = RATE_INFO_BW_80;
    assert(cfg80211_calculate_bitrate_he(&rate) == 12009);
    rate.bw = RATE_INFO_BW_160;
    rate.nss = 1;
    assert(cfg80211_calculate_bitrate_he(&rate) == 12009);
    puts("PASS cfg80211 HE rates, 15 two-stream rows and two narrower links");
}

int main(void)
{
    check_rates();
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
