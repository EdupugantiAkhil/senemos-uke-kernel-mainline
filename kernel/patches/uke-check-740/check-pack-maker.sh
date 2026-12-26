#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the actual read-only property with a simulated service lifetime.
set -euo pipefail
umask 077
src=${1:?Linux source}/drivers/power/supply/qcom_battmgr.c
dir=$(mktemp -d)
trap 'find "$dir" -depth -delete' EXIT
{
cat <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
struct qcom_battmgr_uke_transaction {
	bool desynced, suspended, removing, mifc_uncertain;
	unsigned int generation, firmware_generation, lock;
};
struct qcom_battmgr {
	struct qcom_battmgr_uke_transaction transaction;
	bool service_up;
	unsigned int pack_generation, pack_firmware;
	const char *pack_maker;
	int variant;
};
#define lockdep_assert_held(p) assert(*(p))
#define spin_lock_irqsave(p, flags) do { (flags)=1; assert(!(*(p))++); } while (0)
#define spin_unlock_irqrestore(p, flags) do { assert((flags) && !--(*(p))); } while (0)
enum power_supply_property {
	POWER_SUPPLY_PROP_MANUFACTURER, POWER_SUPPLY_PROP_MODEL_NAME, POWER_SUPPLY_PROP_SERIAL_NUMBER
};
union power_supply_propval { const char *strval; int intval; };
struct power_supply { struct qcom_battmgr *data; };
#define QCOM_BATTMGR_UKE 1
#define power_supply_get_drvdata(p) ((p)->data)
#define qcom_battmgr_bat_read_property(...) (-EOPNOTSUPP)
#define uke_fw_meter(...) assert(0)
C
sed -n '/^static bool qcom_battmgr_uke_can_publish(.*generation)$/,/^}/p' "$src"
sed -n '/^static const char \*uke_pack_maker(/,/^}/p; /^static int qcom_battmgr_bat_get_property(/,/^}/p' "$src"
cat <<'C'
int main(void)
{
	struct qcom_battmgr b = { .variant = 1, .service_up = true };
	struct power_supply p = { &b };
	union power_supply_propval v;
#define read_vendor() qcom_battmgr_bat_get_property(&p, POWER_SUPPLY_PROP_MANUFACTURER, &v)
#define refuses() do { assert(read_vendor()==-ENODATA && !v.strval); } while (0)
	refuses();
	assert(!uke_pack_maker(6) && !uke_pack_maker(8) && !uke_pack_maker(UINT32_MAX));
	b.pack_maker = uke_pack_maker(2);
	assert(!read_vendor() && !strcmp(v.strval, "SUNWODA"));
	b.pack_maker = uke_pack_maker(3);
	assert(!read_vendor() && !strcmp(v.strval, "NVT"));
	b.transaction.generation++; refuses(); b.pack_generation++;
	b.transaction.firmware_generation++; refuses(); b.pack_firmware++;
	b.transaction.suspended=true; refuses(); b.transaction.suspended=false;
	b.transaction.desynced=true; refuses(); b.transaction.desynced=false;
	b.transaction.removing=true; refuses(); b.transaction.removing=false;
	b.transaction.mifc_uncertain=true; refuses(); b.transaction.mifc_uncertain=false;
	b.service_up=false; refuses(); b.service_up=true;
	assert(!read_vendor() && !strcmp(v.strval, "NVT"));
	b.variant=0;
	assert(read_vendor()==-EOPNOTSUPP && !b.transaction.lock);
}
C
} > "$dir/pack.c"
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=undefined "$dir/pack.c" -o "$dir/pack"
"$dir/pack"
echo "PASS pack ID bounds and stale service rejection"
