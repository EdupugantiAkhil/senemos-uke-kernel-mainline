// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef bool spinlock_t;
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; };
enum power_supply_property { POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT = 1 };
union power_supply_propval { int intval; };
enum { QCOM_BATTMGR_UKE = 1, BATTMGR_USB_PROPERTY_GET, BATTMGR_USB_PROPERTY_SET };
enum { USB_ONLINE, USB_TYPE, USB_ADAP_TYPE, USB_CURR_MAX, USB_INPUT_CURR_LIMIT };
enum { POWER_SUPPLY_USB_TYPE_UNKNOWN, POWER_SUPPLY_USB_TYPE_SDP,
       POWER_SUPPLY_USB_TYPE_DCP, POWER_SUPPLY_USB_TYPE_PD = 6 };

#include "supply.h"
struct qcom_battmgr {
	struct qcom_battmgr_usb usb;
	int variant, dev;
	bool service_up, lock;
};
struct power_supply { struct qcom_battmgr *provider; };
struct dwc3 {
#include "fields.h"
	struct power_supply *usb_psy;
	int dev;
};

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define to_delayed_work(p) container_of(p, struct delayed_work, work)
#define mutex_lock(p) do { assert(!*(p)); *(p) = true; } while (0)
#define mutex_unlock(p) do { assert(*(p)); *(p) = false; } while (0)
#define spin_lock_irqsave(p, f) do { (f) = 1; mutex_lock(p); } while (0)
#define spin_unlock_irqrestore(p, f) do { assert((f) == 1); mutex_unlock(p); } while (0)
#define of_machine_is_compatible(s) (!strcmp((s), "xiaomi,uke"))
#define time_before(a, b) ((a) < (b))
#define time_after_eq(a, b) ((a) >= (b))
#define msecs_to_jiffies(ms) (ms)
#define is_power_of_2(n) ({ unsigned long v = (n); v && !(v & (v - 1)); })
#define power_supply_get_drvdata(supply) ((supply)->provider)
#define qcom_battmgr_uke_generation(p) fake_generation
#define dev_info_ratelimited log_info
#define dev_dbg_ratelimited(dev, ...) do { assert(!consumer.vbus_draw_lock); trace[dev]++; } while (0)

static unsigned int info[2], trace[2], reads, sets, guards, retries, cancels;
static int result, guard_error, read_error;
static bool change_generation, change_after_set, mismatch;
static unsigned long jiffies;
static u32 fake_generation;
static struct qcom_battmgr provider;
static struct power_supply supply = { &provider };
static struct dwc3 consumer;

__attribute__((format(printf, 2, 3)))
static void log_info(int dev, const char *format, ...)
{
	assert(!consumer.vbus_draw_lock);
	assert(dev == 0 || dev == 1);
	assert(strstr(format, "budget"));
	info[dev]++;
}

static void schedule_delayed_work(struct delayed_work *work, unsigned long delay)
{
	assert(work == &consumer.vbus_draw_work && delay == 100);
	retries++;
}

static void cancel_delayed_work_sync(struct delayed_work *work)
{
	assert(work == &consumer.vbus_draw_work && !consumer.vbus_draw_lock);
	cancels++;
}

static int qcom_battmgr_uke_port_check(struct qcom_battmgr *p)
{
	assert(p->lock && !consumer.vbus_draw_lock);
	guards++;
	return guard_error;
}

static int qcom_battmgr_request_property(struct qcom_battmgr *p, unsigned int operation,
					 unsigned int property, int value)
{
	assert(p->lock && !consumer.vbus_draw_lock);
	if (operation == BATTMGR_USB_PROPERTY_GET) {
		reads++;
		if (property == USB_CURR_MAX && change_generation)
			fake_generation++;
		if (property == USB_INPUT_CURR_LIMIT && change_after_set)
			fake_generation++;
		return read_error;
	}
	assert(operation == BATTMGR_USB_PROPERTY_SET && property == USB_INPUT_CURR_LIMIT);
	assert(p->usb.online && p->usb.usb_type == POWER_SUPPLY_USB_TYPE_SDP);
	assert(p->usb.adapter_type == POWER_SUPPLY_USB_TYPE_SDP);
	assert(value >= 0 && value <= 500000 && (unsigned int)value <= p->usb.current_max);
	p->usb.current_limit = value + mismatch;
	sets++;
	return 0;
}

static int qcom_battmgr_usb_set_property(struct power_supply *,
					enum power_supply_property,
					const union power_supply_propval *);

static int power_supply_set_property(struct power_supply *psy, enum power_supply_property prop,
				     const union power_supply_propval *value)
{
	assert(!consumer.vbus_draw_lock && psy == &supply);
	result = qcom_battmgr_usb_set_property(psy, prop, value);
	return result;
}

#include "functions.h"

static void submit(unsigned int ma, int expected)
{
	consumer.current_limit = ma;
	consumer.vbus_draw_generation++;
	consumer.vbus_draw_retries = 0;
	result = 1;
	dwc3_vbus_draw_work(&consumer.vbus_draw_work.work);
	assert(!provider.lock && !consumer.vbus_draw_lock);
	assert(result == expected);
}

int main(void)
{
	static const unsigned int requests[] = { 0, 2, 100, 500 };
	unsigned int i;

	provider = (struct qcom_battmgr) {
		.variant = QCOM_BATTMGR_UKE, .service_up = true,
		.usb = { .online = true, .current_max = 1200000,
			 .usb_type = POWER_SUPPLY_USB_TYPE_SDP,
			 .adapter_type = POWER_SUPPLY_USB_TYPE_PD },
	};
	consumer = (struct dwc3) { .dev = 1, .usb_psy = &supply, .vbus_draw_deadline = 5000 };
	for (i = 0; i < 78; i++)
		submit(requests[i % ARRAY_SIZE(requests)], -EINVAL);
	assert(reads == 4 * 78 && !guards && !sets && !retries);
	printf("78 refused requests, provider %u and controller %u reports\n", info[0], info[1]);
	fflush(stdout);
	assert(info[0] == 7 && info[1] == 7);
	assert(trace[0] == 71 && trace[1] == 71);
	for (; i < 4096; i++)
		submit(requests[i % ARRAY_SIZE(requests)], -EINVAL);
	assert(reads == 4 * 4096 && !guards && !sets && !retries);
	assert(info[0] == 13 && info[1] == 13);

	/* Rejection must never grant the host control over a PD contract. */
	provider.usb.adapter_type = POWER_SUPPLY_USB_TYPE_DCP;
	submit(500, -EINVAL);
	assert(info[0] == 14 && !sets);
	provider.usb.adapter_type = POWER_SUPPLY_USB_TYPE_SDP;
	provider.usb.current_max = 100000;
	submit(500, -EINVAL);
	assert(info[0] == 15 && !sets);
	submit(501, -EINVAL);
	assert(info[1] == 14 && !sets);
	provider.usb.current_max = 500000;
	submit(500, 0);
	assert(sets == 1 && guards == 1 && provider.usb.current_limit == 500000);
	submit(0, 0);
	assert(sets == 2 && guards == 1 && !provider.usb.current_limit);

	guard_error = -EPERM;
	submit(500, -EPERM);
	guard_error = 0;
	assert(guards == 2 && sets == 2);
	read_error = -ETIMEDOUT;
	submit(500, -ETIMEDOUT);
	read_error = 0;
	change_generation = true;
	submit(500, -EAGAIN);
	change_generation = false;
	assert(sets == 2 && retries == 1);
	mismatch = true;
	submit(100, -EREMOTEIO);
	mismatch = false;
	change_after_set = true;
	submit(100, -EREMOTEIO);
	change_after_set = false;
	assert(sets == 4 && retries == 1 && info[0] == 17);

	unsigned int before = info[1];
	provider.usb.adapter_type = POWER_SUPPLY_USB_TYPE_PD;
	submit(100, -EINVAL);
	assert(info[0] == 18 && info[1] == before + 1);
	dwc3_vbus_draw_pause(&consumer);
	assert(cancels == 1);
	submit(100, 1);
	dwc3_vbus_draw_resume(&consumer);
	submit(100, -EINVAL);
	assert(info[1] == before + 2 && sets == 4);
	provider.usb.pd_refusals = UINT32_MAX;
	consumer.vbus_draw_refusals = UINT32_MAX;
	submit(500, -EINVAL);
	assert(!provider.usb.pd_refusals && !consumer.vbus_draw_refusals);
	submit(500, -EINVAL);
	assert(provider.usb.pd_refusals == 1 && consumer.vbus_draw_refusals == 1);
	assert(sets == 4 && retries == 1);
	provider.service_up = false;
	submit(500, -EAGAIN);
	assert(retries == 2 && consumer.vbus_draw_retries == 1);
	consumer.vbus_draw_retries = 50;
	dwc3_vbus_draw_work(&consumer.vbus_draw_work.work);
	assert(retries == 2);
	jiffies = consumer.vbus_draw_deadline;
	submit(500, 1);
	assert(retries == 2 && sets == 4);
	puts("USB budget decisions and reporting passed");
}
