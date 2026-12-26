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
#include "uke-pen-state.h"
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
    for (unsigned h3=0; h3<4; ++h3) for (unsigned h4=0; h4<4; ++h4)
        for (unsigned mode=0; mode<256; ++mode) for (unsigned fault=0; fault<4; ++fault) {
            enum uke_pen_state expected = h3>1 || h4>1 || fault>1 ? UKE_PEN_UNKNOWN :
                fault ? UKE_PEN_REALIGN : h3 && h4 ? UKE_PEN_AWAY :
                mode==2 || mode==4 ? UKE_PEN_LINK : UKE_PEN_SEATED;
            assert(uke_pen_decode(h3,h4,mode,fault)==expected);
        }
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
        assert(uke_profile_allows(i, UKE_OBSERVE_XM_USB_LINES) == allowed);
        static const struct {
            int kind;
            int ids[2][6];
        } extra[] = {
            { UKE_OBSERVE_XM_ABSOC, { { 273 }, { 274 } } },
            { UKE_OBSERVE_XM_VENDORS, { { 238, 239 }, { 239, 240 } } },
            { UKE_OBSERVE_XM_CHARGER_STATUS, { { 6, 10, 12 }, { 6, 10, 12 } } },
            { UKE_OBSERVE_XM_CHARGE, { { 187, 236 }, { 187, 237 } } },
            { UKE_OBSERVE_XM_CONNECTOR_STATUS, { { 56, 128, 246, 247, 253 }, { 56, 128, 247, 248, 254 } } },
            { UKE_OBSERVE_XM_USB_LINES, { { 248, 249, 250, 251, 254, 255 }, { 249, 250, 251, 252, 255, 256 } } },
            { UKE_OBSERVE_XM_SMART_POLICY, { { 119, 120 }, { 119, 120 } } },
            { UKE_OBSERVE_XM_AFP_TEMPERATURE, { { 125 }, { 125 } } },
            { UKE_OBSERVE_XM_PEN_HALL, { { 100, 101, 102, 103, 104, 105 }, { 100, 101, 102, 103, 104, 105 } } },
            { UKE_OBSERVE_XM_PEN_TX, { { 97, 98, 99, 106, 107 }, { 97, 98, 99, 106, 107 } } },
            { UKE_OBSERVE_XM_PEN_EVENT, { { 100, 101, 72, 107, 99 }, { 100, 101, 72, 107, 99 } } },
            { UKE_OBSERVE_XM_EMERGENCY, { { -1 }, { 208 } } },
            { UKE_OBSERVE_XM_SPEC_ENABLE, { { -1 }, { 277 } } },
            { UKE_OBSERVE_XM_PACK_VENDOR, { { -1 }, { 279 } } },
            { UKE_OBSERVE_XM_CELL_QMAX, { { 271, 272 }, { -1, -1 } } },
            { UKE_OBSERVE_XM_LIFETIME_MIN, { { 274, 275 }, { -1, -1 } } },
        };
        for (unsigned j = 0; j < ARRAY_SIZE(extra); j++) {
            int kind = extra[j].kind;
            const int *expected = extra[j].ids[shifted];
            bool ok = allowed && expected[0] > 0;

            assert(uke_profile_allows(i, kind) == ok);
            for (int id = 1; id < 287; id++) {
                bool match = false;
                for (int k = 0; k < 6; k++) {
                    if (ok && expected[k] == id) {
                        assert((unsigned)k < uke_snapshots[kind].count);
                        assert(uke_snapshot_wire(kind, i, uke_snapshots[kind].fields[k]) == (u32)id);
                        match = true;
                    }
                }
                assert(uke_snapshot_valid(kind, i, 0x50, id) == match);
                assert(!uke_snapshot_valid(kind, i, 0x51, id));
            }
        }
        uke_focus_pen_304_observe = false;
        assert(!uke_snapshot_valid(UKE_OBSERVE_XM_PEN_EVENT, i, 0x50, 72));
        assert(!uke_snapshot_valid(UKE_OBSERVE_XM_PEN_TX, i, 0x50, 99));
        assert(!uke_snapshot_valid(UKE_OBSERVE_XM_PEN_HALL, i, 0x50, 101));
        uke_focus_pen_304_observe = true;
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
"${CC:-gcc}" -I"$(dirname "$b")" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=all -o "$work/test" "$work/test.c"
"$work/test"
