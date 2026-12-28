// SPDX-License-Identifier: GPL-2.0-only
/* Host-only data and counters for the Linux power supply callbacks. */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t u64;
struct work_struct { int queued; };
struct list_head { int users; };
struct led_trigger {
	pthread_mutex_t leddev_list_lock;
	struct list_head led_cdevs;
	int brightness;
};
struct led_classdev { struct led_trigger *trigger; };
struct device { int kobj; };
struct power_supply {
	struct device dev;
	struct work_struct changed_work;
	struct power_supply_refresh *refresh;
	bool refresh_only, changed, update_groups;
	struct led_trigger *online_trig, *charging_or_full_trig, *charging_trig;
	struct led_trigger *full_trig, *charging_blink_full_solid_trig;
	struct led_trigger *charging_orange_full_green_trig;
};
struct kobj_uevent_env { char buf[128]; int buflen; };
union power_supply_propval { int intval; };
enum { POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_ONLINE };
enum { POWER_SUPPLY_STATUS_DISCHARGING, POWER_SUPPLY_STATUS_CHARGING,
       POWER_SUPPLY_STATUS_FULL };
enum { LED_OFF, LED_FULL = 255, BLINK, GREEN, ORANGE };

static struct power_supply psy;
static struct work_struct *worker;
static struct led_trigger *triggers[6];
static unsigned int status, online, reads[2], events, calls, notices, wake;
static u64 now;
static int fault;
static bool alloc_fail;

#define container_of(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define UEVENT_BUFFER_SIZE 128
#define NSEC_PER_SEC 1000000000ULL
#define dev_to_psy(x) container_of(x, struct power_supply, dev)
#define current_work() worker
#define ktime_get_boottime_ns() now
#define dev_dbg(...) ((void)0)
#define dev_warn(...) ((void)0)
#define likely(x) (x)
#define unlikely(x) (x)
#define spin_lock_irqsave(l, f) ((f) = 1)
#define spin_unlock_irqrestore(l, f) assert(f)
#define sysfs_update_groups(...) 0
#define power_supply_for_each_psy(p, f) ((void)(p))
#define blocking_notifier_call_chain(...) (notices++)
#define pm_stay_awake(p) (wake = 1)
#define pm_relax(p) (wake = 0)
#define schedule_work(w) ((w)->queued = 1)
#define kzalloc(n, gfp) (alloc_fail ? NULL : calloc(1, n))
#define list_empty(l) (!(l)->users)
#define guard(type) pthread_mutex_t *held __attribute__((cleanup(release))) = take

static inline pthread_mutex_t *take(pthread_mutex_t *lock)
{
	assert(!pthread_mutex_lock(lock));
	return lock;
}

static inline void release(pthread_mutex_t **lock)
{
	assert(!pthread_mutex_unlock(*lock));
}

static int power_supply_get_property(struct power_supply *s, int p,
				     union power_supply_propval *v)
{
	assert(s == &psy && (p == 0 || p == 1));
	/* Property access may sleep. No trigger lock can span this call. */
	for (size_t i = 0; i < ARRAY_SIZE(triggers); i++) {
		pthread_mutex_t *lock = &triggers[i]->leddev_list_lock;

		assert(!pthread_mutex_trylock(lock));
		assert(!pthread_mutex_unlock(lock));
	}
	reads[p]++;
	v->intval = p == POWER_SUPPLY_PROP_STATUS ? status : online;
	return fault;
}

static int power_supply_uevent(const struct device *d, struct kobj_uevent_env *env)
{
	union power_supply_propval value;

	assert(d == &psy.dev);
	calls++;
	if (power_supply_get_property(&psy, POWER_SUPPLY_PROP_STATUS, &value))
		return fault;
	env->buf[0] = value.intval;
	env->buflen = 1;
	return 0;
}

#include "refresh.h"

static int emit(void)
{
	struct kobj_uevent_env e = {};
	int ret = power_supply_class_uevent(&psy.dev, &e);

	if (!ret)
		events++;
	return ret;
}

#define kobject_uevent(...) emit()

static void led_trigger_event(struct led_trigger *t, int value)
{
	if (t && t->led_cdevs.users)
		t->brightness = value;
}

#define led_trigger_blink(t, a, b) led_trigger_event(t, BLINK)
#define led_mc_trigger_event(t, v, n, b) led_trigger_event(t, (v)[0] ? ORANGE : GREEN)

#include "prototype.h"
#include "led.h"
#include "worker.h"

static void run(void)
{
	assert(wake && psy.changed && psy.changed_work.queued);
	worker = &psy.changed_work;
	worker->queued = 0;
	power_supply_changed_work(worker);
	worker = NULL;
	assert(!wake && !psy.changed);
}

int main(void)
{
	struct power_supply_led_trigger t[6] = {};
	struct led_trigger **slot[] = {
		&psy.online_trig, &psy.charging_or_full_trig,
		&psy.charging_trig, &psy.full_trig,
		&psy.charging_blink_full_solid_trig,
		&psy.charging_orange_full_green_trig,
	};
	const int levels[][5] = {
		{ LED_OFF, LED_OFF, LED_OFF, LED_OFF, LED_OFF },
		{ LED_FULL, LED_FULL, LED_OFF, BLINK, ORANGE },
		{ LED_FULL, LED_OFF, LED_FULL, LED_FULL, GREEN },
	};
	unsigned int i, n, mask, before, old, sent;

	for (i = 0; i < ARRAY_SIZE(t); i++) {
		t[i].psy = &psy;
		assert(!pthread_mutex_init(&t[i].trig.leddev_list_lock, NULL));
		triggers[i] = &t[i].trig;
		*slot[i] = triggers[i];
	}

	/* A battery has a status trigger group and no online trigger. */
	psy.online_trig = NULL;
	for (i = 0; i < 592; i++) {
		now += NSEC_PER_SEC / 2;
		power_supply_refresh_status(&psy);
		run();
	}
	printf("%u refreshes, %u notifiers, %u status reads, %u broadcasts\n",
	       calls, notices, reads[0], events);
	assert(calls == 592 && notices == 592 && events == 148);
	if (reads[0] != calls || reads[1]) {
		free(psy.refresh);
		return 2;
	}

	psy.online_trig = &t[0].trig;
	for (mask = 0; mask < 64; mask++) {
		for (i = 0; i < ARRAY_SIZE(t); i++)
			t[i].trig.led_cdevs.users = !!(mask & (1U << i));
		for (n = 0; n < 6; n++) {
			status = n % 3;
			online = n / 3;
			for (i = 0; i < ARRAY_SIZE(t); i++)
				t[i].trig.brightness = -1;
			before = reads[0];
			old = reads[1];
			power_supply_refresh_status(&psy);
			run();
			assert(reads[0] - before == 1U + !!(mask & 62));
			assert(reads[1] - old == !!(mask & 1));
			for (i = 0; i < ARRAY_SIZE(t); i++) {
				int want = i ? levels[status][i - 1] : (int)online * LED_FULL;

				if (!(mask & (1U << i)))
					want = -1;
				assert(t[i].trig.brightness == want);
			}
		}
	}

	for (i = 0; i < ARRAY_SIZE(t); i++)
		t[i].trig.led_cdevs.users = 0;
	for (i = 0; i < ARRAY_SIZE(t); i++) {
		struct led_classdev led = { .trigger = &t[i].trig };

		status = POWER_SUPPLY_STATUS_FULL;
		online = 1;
		t[i].trig.brightness = -1;
		t[i].trig.led_cdevs.users = 1;
		before = reads[0];
		old = reads[1];
		assert(!power_supply_led_trigger_activate(&led));
		assert(reads[0] == before + 1 && reads[1] == old + 1);
		assert(t[i].trig.brightness == (i ? levels[status][i - 1] : LED_FULL));
		t[i].trig.led_cdevs.users = 0;
	}

	for (i = 0; i < 3; i++) {
		before = reads[0];
		old = reads[1];
		sent = events;
		if (i == 1)
			power_supply_refresh_status(&psy);
		power_supply_changed(&psy);
		if (i == 2)
			power_supply_refresh_status(&psy);
		run();
		assert(reads[0] == before + 2 && reads[1] == old + 1);
		assert(events == sent + 1);
	}

	/* A failed LED read must leave that output alone until the next sample. */
	t[3].trig.led_cdevs.users = 2;
	t[3].trig.brightness = -1;
	fault = -EIO;
	sent = events;
	power_supply_refresh_status(&psy);
	run();
	assert(events == sent && t[3].trig.brightness == -1);
	fault = 0;
	power_supply_refresh_status(&psy);
	run();
	assert(events == sent + 1 && calls == notices);
	assert(t[3].trig.brightness == LED_FULL);

	/* A supply with no trigger groups still publishes and notifies. */
	for (i = 0; i < ARRAY_SIZE(slot); i++)
		*slot[i] = NULL;
	before = reads[0];
	old = reads[1];
	status = POWER_SUPPLY_STATUS_DISCHARGING;
	power_supply_refresh_status(&psy);
	run();
	assert(reads[0] == before + 1 && reads[1] == old);
	assert(events == sent + 2 && calls == notices);

	/* A sysfs event outside the worker must still succeed. */
	before = reads[0];
	assert(!emit() && reads[0] == before + 1 && calls == notices + 1);

	/* Allocation failure must leave the full publication path intact. */
	free(psy.refresh);
	psy.refresh = NULL;
	alloc_fail = true;
	before = reads[0];
	sent = events;
	for (i = 0; i < 2; i++) {
		power_supply_refresh_status(&psy);
		run();
		assert(!psy.refresh);
	}
	assert(events == sent + 2 && calls == notices + 1 && reads[0] == before + 2);
	alloc_fail = false;
	power_supply_refresh_status(&psy);
	run();
	assert(psy.refresh && events == sent + 3 && calls == notices + 1);

	for (i = 0; i < ARRAY_SIZE(t); i++)
		assert(!pthread_mutex_destroy(&t[i].trig.leddev_list_lock));
	free(psy.refresh);
	puts("LED refresh, all trigger combinations, activation and ordinary change passed");
}
