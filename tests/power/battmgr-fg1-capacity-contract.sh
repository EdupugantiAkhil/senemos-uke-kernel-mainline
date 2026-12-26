#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -Eeuo pipefail
export LC_ALL=C
source_file=$(realpath -e -- "$1")
linux=$(realpath -e -- "$(dirname -- "$source_file")/../../..")
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define IS_ENABLED(x) x
#define READ_ONCE(x) (x)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BUILD_BUG_ON_ZERO(c) ((int)sizeof(char[1-2*!!(c)])-1)
static bool uke_focus_pen_304_observe, uke_dual_gauge_304_observe;
/* The FG1 path uses XM selectors, never the generic battery translation. */
static int qcom_battmgr_uke_battery_property(int property, bool wire)
{
	assert(!wire);
	return property;
}
C
sed -n '/^enum uke_fw_profile {/,/^};/p' "$linux/include/linux/remoteproc/qcom_uke.h"
awk '
    /^#define (UKE_INPUT_SUSPEND_GET|BATTMGR_BAT_PROPERTY_GET|BATT_CHG_FULL(_DESIGN)?)[[:space:]]/ {print}
    /^enum (uke_xm_status_property|qcom_battmgr_uke_mifc_(scalar_)?step) \{/ { emit = 1 }
    /^enum qcom_battmgr_uke_observation_kind \{/,/^struct qcom_battmgr_uke_observation \{/ {
        if (!/^struct qcom_battmgr_uke_observation \{/) { print; next }
        emit = 1
    }
    /^static bool qcom_battmgr_uke_oem_status_property\(/ { emit = 1 }
    emit { print; if (/^}/) emit = 0 }
' "$source_file"
cat <<'C'
int main(void)
{
	const bool enabled = !!CONFIG_BATTERY_QCOM_BATTMGR_UKE_OEM_STATUS;
	struct qcom_battmgr_uke_observation obs = {
		.kind = UKE_OBSERVE_FG1,
		.profile = UKE_FW_MI304,
	};

	assert(UKE_XM_FG1_QMAX == 181);
	assert(UKE_XM_FG1_RM == 182);
	assert(UKE_XM_FG1_FCC == 183);
	assert(UKE_XM_FG1_RSOC == 194);
	assert(UKE_INPUT_SUSPEND_GET == 0x50);
	for (u32 id = 0; id < 300; ++id) {
		bool fg1 = id == 181 || id == 182 || id == 183 || id == 194;

		assert(uke_snapshot_valid(obs.kind, obs.profile, 0x50, id) == fg1);
		assert(!uke_snapshot_valid(obs.kind, obs.profile, 0x51, id));
		if (fg1 || id == 180 || id == 184 || id == 195) {
			assert(qcom_battmgr_uke_oem_status_property(id, NULL) == (fg1 && enabled));
			assert(qcom_battmgr_uke_oem_status_property(id, &obs) == (fg1 && enabled));
		}
	}
	obs.kind = UKE_OBSERVE_FG_AGING;
	assert(!qcom_battmgr_uke_oem_status_property(UKE_XM_FG1_QMAX, &obs));
	assert(qcom_battmgr_uke_oem_status_property(UKE_XM_FG1_RM, &obs) == enabled);
	obs.kind = UKE_OBSERVE_DUAL_AGING;
	assert(!qcom_battmgr_uke_oem_status_property(UKE_XM_FG1_FCC, &obs));
}
C
} > "$temp/check.c"
for mode in 0 1; do
    "${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
        -DCONFIG_BATTERY_QCOM_BATTMGR_UKE_OEM_STATUS=$mode "$temp/check.c" -o "$temp/check"
    "$temp/check"
done
for field in QMAX RM FCC RSOC; do
    lower=${field,,}
    grep -A1 -Fx "UKE_OEM_STATUS_ATTR(uke_oem_fg1_${lower}_raw, UKE_INPUT_SUSPEND_GET," "$source_file" |
        grep -F "UKE_XM_FG1_${field}, true);" >/dev/null
    grep -F "&dev_attr_uke_oem_fg1_${lower}_raw.attr.attr," "$source_file" >/dev/null
done
printf '%s\n' 'FG1 fixed GET allowlist, signed values and disabled configuration passed.'
