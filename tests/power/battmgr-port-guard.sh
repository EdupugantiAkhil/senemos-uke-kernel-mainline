#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the compiled driver helpers with a synthetic IIO and firmware backend.
set -euo pipefail
header=${1:?Pass prepared Linux sources}/drivers/power/supply/qcom_battmgr_uke_control.h
dir=$(mktemp -d)
trap 'find "$dir" -depth -delete' EXIT
{
cat <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

typedef int64_t s64;
typedef int32_t s32;
typedef uint32_t u32;
enum { BATTMGR_BAT_PROPERTY_GET = 20, BATT_HEALTH, BATT_PRESENT, BATT_TEMP,
       BATT_VOLT_NOW, BATT_CURR_NOW, POWER_SUPPLY_HEALTH_GOOD,
       UKE_INPUT_SUSPEND_GET, UKE_INPUT_SUSPEND_SET, UKE_INPUT_SUSPEND_PROPERTY };
typedef uint64_t u64;
#define BIT(i) (1U << (i))
#define NSEC_PER_SEC 1000000000ULL
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define spin_lock_irqsave(a, b) ((void)(a), (b) = 0)
#define spin_unlock_irqrestore(a, b) ((void)(b))
#define IS_ERR(c) (!(c))
#define PTR_ERR(c) (-ENODEV)
#define lockdep_assert_held(l) ((void)0)
#define capable(cap) (admin)
#define mutex_trylock(l) (!busy)
#define mutex_unlock(l) ((void)0)
#define cpu_to_le32(v) (v)
#define dev_get_drvdata(dev) ((dev)->data)
#define dev_warn_ratelimited(dev, fmt, code) (warning = (code))
#define sysfs_emit(buf, fmt, ...) (1)
enum { BATTMGR_USB_PROPERTY_GET = 1, BATTMGR_USB_PROPERTY_SET, USB_ONLINE,
       QCOM_BATTMGR_UKE, PMIC_GLINK_OWNER_BATTMGR, PMIC_GLINK_REQ_RESP,
       USB_MOISTURE_EN = 8, USB_MOISTURE_STATUS = 9 };
struct qcom_battmgr_property_request {
	struct { u32 owner, type, opcode; } hdr;
	u32 property, value;
};
struct device_attribute { int unused; };
struct device { void *parent, *data; };
static unsigned int alert_events;
static void sysfs_notify_dirent(void *node)
{
	assert(node == &alert_events);
	alert_events++;
}
struct qcom_battmgr_uke_transaction {
	void *alert_node;
	int lock;
	u64 instance_ns;
	u32 generation, firmware_generation, source_generation;
	bool desynced, suspended, removing;
};
struct qcom_battmgr {
	struct qcom_battmgr_uke_transaction transaction;
	bool service_up;
	int variant;
	struct { bool present; } info;
	struct { u32 health, temperature, voltage_now; int current_now; } status;
	struct { u32 moisture_enabled, moisture_status, online; } usb;
	struct {
		int external_min[3], external_max[3];
		bool moisture_enabling, moisture_uncertain;
		u32 moisture_generation, voltage_min_uv, voltage_max_uv, current_abs_max_ua;
		int temperature_min, temperature_max;
		bool input_suspended, safety_request;
	} control;
	struct {
		u64 received_ns, dry_since_ns, dry_last_ns;
		u32 generation, firmware, source, enabled, moisture, dry_samples, faults;
		u64 inhibit_readback_ns;
		bool inhibit_uncertain, wet_latched, inhibit_owned, inhibit_verified;
	} protection;
	struct device *dev;
};
static bool suspended, discard_suspend;
static int pauses, resumes;
static int error, warning, calls, writes, held;
static bool admin = true, busy, qualified, wet_reply, ignored, source_change;
static u64 clock_ns = 1, delta;
static u64 ktime_get_boottime_ns(void) { return clock_ns += delta; }
static u32 qcom_battmgr_uke_generation(struct qcom_battmgr *b)
{
	return b->transaction.generation;
}
static int qcom_battmgr_uke_control_check(struct qcom_battmgr *b)
{
	return qualified ? 0 : -EACCES;
}
static bool qcom_battmgr_uke_control_live(struct qcom_battmgr *b, bool owner)
{
	return qualified && owner;
}
static int qcom_battmgr_request_property(struct qcom_battmgr *b, int op, int p, int value)
{
	if (op == BATTMGR_BAT_PROPERTY_GET) {
		assert(p >= BATT_HEALTH && p <= BATT_CURR_NOW && !value);
		return error == p ? -EIO : 0;
	}
	assert(op == BATTMGR_USB_PROPERTY_GET && !value);
	assert(p == USB_ONLINE || p == USB_MOISTURE_EN || p == USB_MOISTURE_STATUS);
	return error == p ? -EIO : 0;
}
static int qcom_battmgr_request(struct qcom_battmgr *b,
		struct qcom_battmgr_property_request *r, size_t length)
{
	if (r->property == UKE_INPUT_SUSPEND_PROPERTY) {
		assert(qualified && b->control.safety_request && length == sizeof(*r));
		if (r->hdr.opcode == UKE_INPUT_SUSPEND_GET) {
			b->control.input_suspended = suspended;
		} else {
			assert(r->hdr.opcode == UKE_INPUT_SUSPEND_SET && r->value <= 1);
			if (r->value)
				pauses++;
			else
				resumes++;
			if (!discard_suspend)
				suspended = r->value;
		}
		return 0;
	}
	assert(qualified && !b->usb.online && !b->usb.moisture_status);
	assert(length == sizeof(*r) && r->hdr.opcode == BATTMGR_USB_PROPERTY_SET);
	assert(r->property == USB_MOISTURE_EN && r->value == 1);
	assert(b->control.moisture_enabling && b->control.moisture_uncertain);
	writes++;
	b->usb.moisture_enabled = !ignored;
	b->usb.moisture_status = wet_reply;
	b->transaction.source_generation += source_change;
	return 0;
}
enum iio_chan_type { IIO_TEMP, OTHER };
struct iio_channel { int val, fail; enum iio_chan_type type; } channels[3];
static struct iio_channel *iio_channel_get(void *parent, const char *name)
{
	int i = !strcmp(name, "charger") ? 0 : !strcmp(name, "connector") ? 1 : 2;
	assert(i != 2 || !strcmp(name, "connector2"));
	calls++;
	if (channels[i].fail == -ENODEV)
		return NULL;
	held++;
	return channels + i;
}
static int iio_get_channel_type(struct iio_channel *c, enum iio_chan_type *type)
{
	*type = c->type;
	return 0;
}
static int iio_read_channel_processed(struct iio_channel *c, int *t)
{
	*t = c->val;
	return c->fail;
}
static void iio_channel_release(struct iio_channel *c) { held--; }
C
sed -n '/^struct qcom_battmgr_uke_protection {/,/^static struct device_attribute dev_attr_uke_charge_protection =/ { /^static struct device_attribute/!p; }
        /^static int qcom_battmgr_uke_moisture_enable(/,/^}/p
        /^static int qcom_battmgr_uke_input_suspend(/,/^static ssize_t uke_charge_wet_guard_store(/ { /^static ssize_t/!p; }' "$header"
cat <<'C'
int main(void)
{
	struct device dev = { 0 };
	struct qcom_battmgr b, base = {
		.transaction.alert_node = &alert_events,
		.dev = &dev, .service_up = true, .variant = QCOM_BATTMGR_UKE,
		.control.external_max = { 100000, 100000, 100000 },
	};
	const int input[] = { 0, 30860, 59999, 60000, 60001, 70000 };
	unsigned int tests = 0;
	dev.data = &b;
#define check(x) do { assert((x) && held == 0); tests++; } while (0)
#define observe() uke_charge_protection_show(&dev, NULL, NULL)
#define enable() qcom_battmgr_uke_moisture_enable(&b)
	/* No event on unchanged samples. Every changed mask wakes the reader. */
	for (unsigned int a = 0; a < 32; a++) {
		for (unsigned int c = 0; c < 32; c++) {
			b = base;
			uke_set_alert_locked(&b, a & 1, a >> 1);
			alert_events = 0;
			uke_set_alert_locked(&b, c & 1, c >> 1);
			check(uke_alert_mask_locked(&b) == c);
			check(alert_events == (a != c));
			uke_set_alert_locked(&b, c & 1, c >> 1);
			check(alert_events == (a != c));
		}
	}
	b = base;
	b.transaction.alert_node = NULL;
	alert_events = 0;
	uke_set_alert_locked(&b, true, 15);
	check(uke_alert_mask_locked(&b) == 31 && !alert_events);
	b = base;
	admin = false;
	check(observe() == -EPERM);
	admin = true;
	busy = true;
	check(observe() == -EBUSY);
	busy = false;
	check(observe() == 1 && !calls && !writes);
	check(qcom_battmgr_uke_protection_guard(&b) == -EACCES);
	for (unsigned int x = 0; x < ARRAY_SIZE(input); x++)
	for (unsigned int y = 0; y < ARRAY_SIZE(input); y++) {
		b = base;
		b.usb.online = 1;
		b.protection.dry_samples = 3;
		b.protection.dry_since_ns = 1;
		channels[1].val = input[x];
		channels[2].val = input[y];
		calls = warning = 0;
		bool hot = input[x] > 60000 || input[y] > 60000;
		check(observe() == 1 && calls == 2 && !writes);
		check(warning == (hot ? -ERANGE : 0));
		check(b.protection.faults == (unsigned int)hot);
		check(b.protection.dry_samples == (hot ? 0U : 3U));
		check(b.protection.dry_since_ns == (hot ? 0U : 1U));
		check(qcom_battmgr_uke_external_guard(&b) == (hot ? -ERANGE : 0));
		channels[1].val = channels[2].val = 31000;
		check(observe() == 1 && b.protection.faults == (unsigned int)hot);
	}
	for (int i = 1; i <= 2; i++) {
		for (int fault = 0; fault <= 2; fault++) {
			b = base;
			b.usb.online = 1;
			int failure = fault == 0 ? -EIO : fault == 1 ? -ENODEV : -ENODATA;
			channels[i].fail = fault == 2 ? 0 : failure;
			channels[i].type = fault == 2 ? OTHER : IIO_TEMP;
			check(qcom_battmgr_uke_port_check(&b) == failure);
			check(!b.protection.faults);
			channels[3-i].val = 61000;
			b.usb.moisture_status = 1;
			b.protection.faults = 2;
			check(observe() == 1 && warning == -ERANGE);
			check(b.protection.wet_latched && b.protection.faults == 3 && !writes);
			memset(channels, 0, sizeof(channels));
		}
	}
	for (int i = 0; i < 3; i++) {
		b = base;
		error = i == 0 ? USB_ONLINE : i == 1 ? USB_MOISTURE_EN : USB_MOISTURE_STATUS;
		channels[2].val = 65000;
		check(observe() == (i ? -EIO : 1));
		check(b.protection.faults == 1 && !writes);
	}
	error = 0;
	channels[2].val = 31000;
	b = base;
	check(enable() == -EACCES && !writes);
	qualified = true;
	b.usb.online = 1;
	check(enable() == -EBUSY && !writes);
	b.usb.online = 0;
	b.usb.moisture_status = 1;
	check(enable() == -EACCES && b.protection.wet_latched && !writes);
	b = base;
	b.usb.moisture_enabled = 1;
	check(enable() == 0 && !writes);
	b = base;
	check(enable() == 0 && writes == 1 && !b.control.moisture_uncertain);
	for (int i = 0; i < 3; i++) {
		b = base;
		wet_reply = i == 0;
		ignored = i == 1;
		source_change = i == 2;
		int before = writes;
		check(enable() == -EREMOTEIO && b.control.moisture_uncertain);
		check(b.protection.wet_latched == wet_reply);
		check(enable() == -EUCLEAN && writes == before + 1);
	}
	#define guard() qcom_battmgr_uke_wet_guard(&b)
	base.usb.moisture_enabled = 1;
	base.usb.online = 1;
	base.info.present = true;
	base.status.health = POWER_SUPPLY_HEALTH_GOOD;
	base.control.temperature_max = 10;
	base.control.voltage_max_uv = 10;
	for (int i = 0; i < 6; i++) {
		b = base;
		int count = pauses;
		channels[1].val = i == 0 ? 61000 : 31000;
		channels[2].val = i == 1 ? 61000 : 31000;
		b.usb.moisture_status = i == 2;
		b.usb.moisture_enabled = i != 3;
		channels[1].fail = i == 4 ? -EIO : 0;
		b.status.temperature = i == 5 ? 10 : 0;
		qualified = false;
		check(guard() == -EACCES && !suspended && pauses == count);
		qualified = true;
		alert_events = 0;
		check(guard() == 0 && suspended && pauses == count + 1);
		check(alert_events == 1);
		check(b.protection.inhibit_verified && b.protection.inhibit_owned);
		check(guard() == 0 && pauses == count + 1);
		b.usb = base.usb;
		b.status = base.status;
		memset(channels, 0, sizeof(channels));
		for (int n = 0; n < 15; n++) {
			clock_ns += 2 * NSEC_PER_SEC;
			check(guard() == 0 && suspended);
		}
		clock_ns += 2 * NSEC_PER_SEC;
		check(guard() == 0 && !suspended && resumes == count + 1);
		check(!b.protection.faults && !b.protection.wet_latched);
		check(alert_events == 2);
	}
	b = base;
	suspended = true;
	b.usb.moisture_status = 1;
	check(guard() == 0 && !b.protection.inhibit_owned);
	b.usb.moisture_status = 0;
	for (int n = 0; n < 18; n++) {
		clock_ns += 2 * NSEC_PER_SEC;
		check(guard() == 0 && suspended);
	}
	check(resumes == 6);
	b = base;
	suspended = false;
	discard_suspend = true;
	channels[2].val = 61000;
	check(guard() == -EREMOTEIO && !b.protection.inhibit_verified);
	check(guard() == -EUCLEAN && pauses == 7 && resumes == 6);
	b = base;
	channels[2].val = 31000;
	alert_events = 0;
	for (int n = 0; n < 43200; n++) {
		clock_ns += 2 * NSEC_PER_SEC;
		check(observe() == 1);
	}
	check(alert_events == 0);
	b.usb.moisture_status = 1;
	check(observe() == 1 && alert_events == 1);
	check(observe() == 1 && alert_events == 1);
	channels[2].val = 61000;
	check(observe() == 1 && alert_events == 2);
	printf("%u synthetic connector and moisture checks passed\n", tests);
}
C
} > "$dir/check.c"
"${CC:-gcc}" -std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter -UNDEBUG \
    -fsanitize=undefined -fno-sanitize-recover=all "$dir/check.c" -o "$dir/check"
"$dir/check"
