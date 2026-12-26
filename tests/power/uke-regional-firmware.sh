#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the prepared driver's own tables and admission functions on the host.
set -euo pipefail
linux=$(realpath -e "${1:?Pass the prepared Linux tree}")
b=$linux/drivers/power/supply/qcom_battmgr.c
work=$(mktemp -d)
trap 'find "$work" -depth -delete' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define BUILD_BUG_ON_ZERO(c) ((int)sizeof(char[1-2*!!(c)])-1)
#define READ_ONCE(x) (x)
#define BATT_CHG_FULL 1
#define BATT_CHG_FULL_DESIGN 2
#define BATTMGR_BAT_PROPERTY_GET 0x30
#define UKE_INPUT_SUSPEND_GET 0x50
static bool uke_focus_pen_304_observe = true, uke_dual_gauge_304_observe = true;
static int qcom_battmgr_uke_battery_property(int n, bool wire) { return n + wire; }
C
sed '/^#include/d' "$linux/include/linux/remoteproc/qcom_uke.h" \
    "$linux/drivers/remoteproc/qcom_uke_profiles.h"
sed -n '/^enum uke_xm_status_property {/,/^};/p
        /^enum qcom_battmgr_uke_observation_kind {/,/^struct qcom_battmgr_uke_observation {/ {
            /^struct qcom_battmgr_uke_observation {/!p
        }' "$b"
cat <<'C'
int main(void)
{
    static const unsigned int old[] = {241,242,244,258,259,260,266};
    static const unsigned int recent[] = {242,243,245,259,260,261,267};
    static const int kinds[] = {
        UKE_OBSERVE_XM_DEPTH, UKE_OBSERVE_XM_DEPTH, UKE_OBSERVE_XM_HEALTH,
        UKE_OBSERVE_XM_THERMAL_TIME, UKE_OBSERVE_XM_THERMAL_TIME,
        UKE_OBSERVE_XM_THERMAL_TIME, UKE_OBSERVE_XM_QBG
    };
    for (unsigned int i = 0; i < ARRAY_SIZE(uke_mdt_hashes); ++i) {
        bool shifted = i == UKE_FW_EU401 || i == UKE_FW_CN404 || i == UKE_FW_CN405;
        bool allowed = shifted || i == UKE_FW_MI304 || i == UKE_FW_MI305 || i == UKE_FW_IN306;
        assert(uke_profile_allows(i, UKE_OBSERVE_CAPACITY));
        assert(!uke_profile_allows(i, UKE_OBSERVE_PAIR));
        assert(uke_profile_allows(i, UKE_OBSERVE_PEN_DOCK) == (i == UKE_FW_MI304));
        assert(uke_profile_allows(i, UKE_OBSERVE_XM_FRACTION) == allowed);
        assert(uke_profile_allows(i, UKE_OBSERVE_FG_EXTREMA) == allowed);
        assert(uke_profile_allows(i, UKE_OBSERVE_XM_USB_LINES) == (i == UKE_FW_MI304));
        for (unsigned int n = 0; n < ARRAY_SIZE(old); ++n) {
            u32 wire = shifted ? recent[n] : old[n];
            assert(uke_snapshot_wire(kinds[n], i, old[n]) == wire);
            assert(uke_snapshot_valid(kinds[n], i, 0x50, wire) == allowed);
            assert(!uke_snapshot_valid(kinds[n], i, 0x51, wire));
            assert(!uke_snapshot_valid(kinds[n], i, 0x50, 262));
        }
        assert(!uke_snapshot_valid(UKE_OBSERVE_XM_THERMAL_TIME, i, 0x50, shifted ? 258 : 261));
        if (i < UKE_FW_MI304) continue;
        for (unsigned int image = UKE_ADSP; image <= UKE_WPSS; image += 2) {
            const char *hash = uke_mdt_hashes[i][image];
            assert(strlen(hash) == 64);
            if (image == UKE_WPSS) {
                assert(uke_match_pair(image, hash, NULL) == i);
                continue;
            }
            assert(uke_match_pair(image, hash, NULL) == UKE_FW_MIXED);
            assert(uke_match_pair(image, hash, "other") == UKE_FW_MIXED);
            for (unsigned int j = UKE_FW_MI304; j < ARRAY_SIZE(uke_mdt_hashes); ++j)
                assert(uke_match_pair(image, hash, uke_mdt_hashes[j][image+1]) ==
                       (i == j ? i : UKE_FW_MIXED));
        }
        puts(uke_fw_name(i));
    }
    assert(uke_match_pair(UKE_ADSP, "new", "new") == UKE_FW_UNKNOWN);
    assert(uke_match_pair(UKE_WPSS, "new", NULL) == UKE_FW_UNKNOWN);
    assert(!uke_profile_allows(UKE_FW_MI304, -1));
    assert(!uke_profile_allows(UKE_FW_MI304, ARRAY_SIZE(uke_snapshots)));
}
C
} > "$work/test.c"
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=all -o "$work/test" "$work/test.c"
"$work/test"
