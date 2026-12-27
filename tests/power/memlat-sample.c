/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint64_t u64;
typedef uint32_t u32;
typedef unsigned int cpumask_t;
#define div64_u64(a, b) ((a) / (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define ____cacheline_aligned_in_smp __attribute__((aligned(64)))
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define to_delayed_work(p) container_of(p, struct delayed_work, work)
#include "uke-memlat-policy.h"

struct mutex { bool held; };
struct hlist_node { int unused; };
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; };
struct perf_event { unsigned int cpu, index; };
enum uke_power_mode { UKE_BALANCED, UKE_SAVER, UKE_PERFORMANCE };
#include "state.h"

static struct uke_memlat state;
static struct perf_event events[UKE_MEMLAT_CPUS][UKE_MEMLAT_EVENTS];
static enum uke_power_mode profile;
#define UKE_M_QUIET (1U << 8)
static unsigned int mobile_flags;
static unsigned int uke_mobile_flags(void) { return mobile_flags; }
static unsigned int online, active, epoch, dispatches, callbacks, reads, polls, queues;
static unsigned int owner, fail_event, skip_owner, multiplex, rotation, became_idle;
static unsigned int single, batch;
static bool hotplug_locked, in_callback;

#define for_each_online_cpu(id) for ((id) = 0; (id) < UKE_MEMLAT_CPUS; (id)++) \
	if (online & (1U << (id)))
#define for_each_cpu_and(id, a, b) for ((id) = 0; (id) < UKE_MEMLAT_CPUS; (id)++) \
	if (*(a) & *(b) & (1U << (id)))
#define cpumask_clear(mask) (*(mask) = 0)
#define __cpumask_set_cpu(cpu, mask) (*(mask) |= 1U << (cpu))
#define cpumask_weight(mask) __builtin_popcount(*(mask))
#define cpumask_first(mask) __builtin_ctz(*(mask))
#define cpumask_equal(a, b) (*(a) == *(b))
#define cpumask_empty(mask) (!*(mask))
#define for_each_cpu(id, mask) for_each_cpu_and(id, mask, mask)
#define msecs_to_jiffies(ms) (ms)

static enum uke_power_mode qcom_uke_power_mode(void) { return profile; }
static void cpus_read_lock(void) { assert(!hotplug_locked); hotplug_locked = true; }
static void cpus_read_unlock(void) { assert(hotplug_locked && !state.lock.held); hotplug_locked = false; }
static void mutex_lock(struct mutex *m) { assert(hotplug_locked && !m->held); m->held = true; }
static void mutex_unlock(struct mutex *m) { assert(hotplug_locked && m->held); m->held = false; }
static bool idle_cpu(int id)
{
	assert(hotplug_locked && state.lock.held && (online & (1U << id)));
	return !(active & (1U << id));
}

static unsigned int smp_processor_id(void)
{
	assert(in_callback);
	return owner;
}

static u64 ktime_get_ns(void)
{
	assert(in_callback);
	return (u64)epoch * 8000000 + owner * 1000;
}

static int perf_event_read_local(struct perf_event *event, u64 *value, u64 *enabled, u64 *running)
{
	static const u64 scale[] = { 3000, 2000000, 110, 60 };

	assert(event && in_callback && event->cpu == owner && event->index < UKE_MEMLAT_EVENTS);
	reads++;
	if (event->index + 1 == fail_event)
		return -1;
	*value = epoch * scale[event->index] * (owner + 1);
	*enabled = (u64)epoch * 8000000;
	*running = *enabled - (event->index + 1 == multiplex);
	return 0;
}

static void invoke(unsigned int id, void (*fn)(void *), void *data)
{
	assert(!idle_cpu(id) && state.cpu[id].event[UKE_MEMLAT_EVENTS - 1]);
	owner = id;
	callbacks++;
	in_callback = true;
	fn(data);
	in_callback = false;
}

static int smp_call_function_single(unsigned int id, void (*fn)(void *), void *data, bool wait)
{
	assert(wait && hotplug_locked && state.lock.held && !in_callback);
	single++;
	dispatches++;
	if (skip_owner == id + 1)
		return -1;
	invoke(id, fn, data);
	return 0;
}

/* Rotate completion order so no loop index can stand in for the event owner. */
static void on_each_cpu_cond_mask(bool (*cond)(int, void *), void (*fn)(void *),
				  void *data, bool wait, const cpumask_t *readers)
{
	unsigned int i, mask = 0;

	assert(wait && hotplug_locked && state.lock.held && !in_callback);
	assert(cpumask_weight(readers) > 1);
	batch++;
	dispatches++;
	active &= ~became_idle;
	for_each_cpu(i, readers)
		if (cond(i, data))
			mask |= 1U << i;
	for (i = 0; i < UKE_MEMLAT_CPUS; i++) {
		owner = (rotation + UKE_MEMLAT_CPUS - i) % UKE_MEMLAT_CPUS;
		if (!(mask & (1U << owner)))
			continue;
		if (skip_owner == owner + 1)
			continue;
		invoke(owner, fn, data);
	}
}

static int uke_memlat_commit(struct uke_memlat *p, const u32 vote[2])
{
	assert(hotplug_locked && p->lock.held && !in_callback);
	polls++;
	memcpy(p->vote, vote, sizeof(p->vote));
	return 0;
}

static unsigned int last_delay;
static void queue_delayed_work(struct workqueue_struct *queue, struct delayed_work *work,
			       unsigned int delay)
{
	assert(hotplug_locked && state.lock.held && !state.suspended);
	assert(queue == state.queue && work == &state.work && delay == (state.quiet_samples == 8 ? 16 : 8));
	last_delay = delay;
	queues++;
}

#include "worker.h"

static void setup(unsigned int mask)
{
	unsigned int i, j;

	assert(!hotplug_locked && !state.lock.held && !in_callback);
	memset(&state, 0, sizeof(state));
	profile = UKE_BALANCED;
	online = (1U << UKE_MEMLAT_CPUS) - 1;
	active = mask;
	epoch = dispatches = callbacks = reads = polls = queues = 0;
	fail_event = skip_owner = multiplex = became_idle = single = batch = 0;
	for (i = 0; i < UKE_MEMLAT_CPUS; i++)
		for (j = 0; j < UKE_MEMLAT_EVENTS; j++) {
			events[i][j] = (struct perf_event){ i, j };
			state.cpu[i].event[j] = &events[i][j];
		}
	state.monitors = 2;
	for (i = 0; i < 2; i++) {
		struct uke_memlat_monitor *m = &state.monitor[i];

		m->cpus = i ? 0x55 : 0xff;
		m->group = i;
		m->rows = UKE_MEMLAT_CPUS;
		for (j = 0; j < m->rows; j++)
			m->map[j] = (struct uke_memlat_row){ (j + 1) * 250000, (j + 1) * (i + 1) * 10000 };
		assert(uke_memlat_map_valid(m->map, m->rows, 500000));
	}
}

static void sample(void)
{
	epoch++;
	uke_memlat_sample(&state.work.work);
	assert(!hotplug_locked && !state.lock.held && !in_callback);
	assert(dispatches <= state.samples && polls == state.samples && queues == state.samples);
}

static u32 level(unsigned int mask)
{
	unsigned int n = 0;

	for (; mask; mask >>= 1)
		n++;
	return n;
}

int main(void)
{
	unsigned int mask, i;

	for (rotation = 0; rotation < UKE_MEMLAT_CPUS; rotation++) {
		for (mask = 0; mask < 256; mask++) {
			unsigned int n = __builtin_popcount(mask);

			setup(mask);
			sample();
			assert(!state.vote[0] && !state.vote[1] && state.rejected == n);
			sample();
			assert(dispatches == (n ? 2U : 0U) && callbacks == 2 * n && reads == 8 * n);
			assert(single == (n == 1 ? 2U : 0U) && batch == (n > 1 ? 2U : 0U));
			assert(state.vote[0] == level(mask) * 10000);
			assert(state.vote[1] == level(mask & 0x55) * 20000);
			for (i = 0; i < UKE_MEMLAT_CPUS; i++)
				assert(state.cpu[i].timestamp == ((mask & (1U << i)) ? 16000000 + i * 1000 : 0));
			active = 0;
			sample();
			assert(!state.vote[0] && !state.vote[1] && reads == 8 * n);
			active = mask;
			sample();
			assert(!state.vote[0] && !state.vote[1] && state.rejected == 2 * n);
		}
	}
	for (i = 1; i <= UKE_MEMLAT_EVENTS; i++) {
		struct uke_memlat_count before[UKE_MEMLAT_EVENTS];

		setup(1);
		sample();
		memcpy(before, state.cpu[0].previous, sizeof(before));
		fail_event = i;
		sample();
		assert(state.rejected == 2 && !state.cpu[0].timestamp && !state.vote[0]);
		assert(!memcmp(before, state.cpu[0].previous, sizeof(before)));
		assert(reads == 4 + i);
		fail_event = 0;
		sample();
		assert(!state.vote[0] && state.rejected == 3);
		sample();
		assert(state.vote[0] == 10000);
		multiplex = i;
		sample();
		assert(!state.vote[0] && state.rejected == 4);
		multiplex = 0;
		sample();
		assert(!state.vote[0] && state.rejected == 5);
		sample();
		assert(state.vote[0] == 10000);
	}

	setup(4);
	sample();
	skip_owner = 3;
	sample();
	assert(!state.cpu[2].timestamp && !state.vote[0] && single == 2 && callbacks == 1);
	setup(0xff);
	sample();
	became_idle = 0xf0;
	sample();
	assert(state.vote[0] == 40000 && callbacks == 12 && reads == 48);
	for (i = 4; i < 8; i++)
		assert(!state.cpu[i].timestamp);
	setup(0xff);
	sample();
	skip_owner = 8;
	sample();
	assert(!state.cpu[7].timestamp && state.vote[0] == 70000 && state.rejected == 9);
	skip_owner = 0;
	sample();
	assert(state.vote[0] == 70000);
	sample();
	assert(state.vote[0] == 80000);
	online &= ~0x80U;
	sample();
	assert(state.vote[0] == 70000);
	profile = UKE_SAVER;
	sample();
	assert(state.vote[0] == 60000 && state.vote[1] == 120000);
	profile = UKE_PERFORMANCE;
	sample();
	assert(state.vote[0] == 80000 && state.vote[1] == 160000);
	state.cpu[3].event[3] = NULL;
	sample();
	assert(!state.vote[0] && !state.vote[1]);
	active &= ~(1U << 3);
	sample();
	assert(state.vote[0] == 80000);
	state.suspended = true;
	sample();
	assert(state.samples == 9);
	setup(1);
	profile = UKE_SAVER;
	state.monitors = 0;
	for (int i = 0; i < 8; i++) {
		sample();
		assert(last_delay == 8);
	}
	sample();
	assert(last_delay == 16 && state.reduced_polls == 1);
	state.monitors = 2;
	sample();
	assert(last_delay == 8 && state.vote[0] && !state.quiet_samples);
	setup(1);
	state.monitors = 0;
	mobile_flags = UKE_M_QUIET;
	for (int i = 0; i < 9; i++)
		sample();
	assert(last_delay == 16 && state.reduced_polls == 1);
	mobile_flags = 0;
	sample();
	assert(last_delay == 8 && !state.quiet_samples);
	puts("MEMLAT worker passed 256 masks, eight callback orders, partial reads, multiplexing, missing events, hotplug, profiles and suspend");
	return 0;
}
