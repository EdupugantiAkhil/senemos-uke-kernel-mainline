// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint64_t u64;
typedef uint32_t u32;
#define BIT(i) (1U << (i))
#include "abi.h"
#define NSEC_PER_MSEC 1000000ULL
#define NSEC_PER_SEC 1000000000ULL
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define lower_32_bits(x) ((u32)(x))
#define upper_32_bits(x) ((x) >> 32)
#define min(a,b) ((a) < (b) ? (a) : (b))
#define min_not_zero(a,b) ((a) ? min(a,b) : (b))
#define div_u64(x,y) ((x)/(y))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,y) ((x)=(y))
#define smp_load_acquire(x) (*(x))
#define EXPORT_SYMBOL_GPL(x)
#define DEFINE_SPINLOCK(x) int x
#define spin_lock_irqsave(x,y) do { assert(!(*x)); (*x) = 1; (y) = 0; } while (0)
#define spin_unlock_irqrestore(x,y) do { assert(*x && !(y)); (*x) = 0; } while (0)
#define DECLARE_DEFERRABLE_WORK(x,y) int x
#define DECLARE_WORK(x,y) int x
#define msecs_to_jiffies(x) (x)
#define queue_work(x,y) notify_change_test()
#define mod_delayed_work(x,y,z) assert((z)>0 && (z)<=120000)
#define sysfs_notify(x,y,z) (++notices)
#define for_each_possible_cpu(i) for (i = 0; i < 8; ++i)
enum { UKE_BALANCED, UKE_SAVER, UKE_PERFORMANCE };
struct work_struct { int unused; };
static unsigned notices, profile, pressure;
static u64 now;
static void notify_change_test(void);
static u64 ktime_get_boottime_ns(void) { return now * NSEC_PER_MSEC; }
static u32 qcom_uke_power_mode(void) { return profile; }
static u32 cpufreq_get_pressure(int cpu) { return cpu == 6 ? pressure : 0; }
#include "engine.h"
static void notify_change_test(void) { mobile_notify_change(NULL); }

static void step(u64 ms)
{
	u64 total = 0;

	now += ms;
	policy_tick(NULL);
	for (unsigned i = 0; i < ARRAY_SIZE(modes); i++)
		total += mobile.time_ms[i];
	assert(total == now);
	assert(!mobile.next || mobile.next > now);
	assert((mobile.policy & 255) < ARRAY_SIZE(modes));
	assert(!(fast_flags & UKE_M_GUARD) || !(fast_flags & (UKE_M_DEEP | UKE_M_DOZE)));
}

#define kcompactd_work_requested(pgdat) request
#define kswapd_is_running(pgdat) reclaim
#define MAX_SCHEDULE_TIMEOUT 9999999L
#define HPAGE_PMD_NR 512U
#define max_t(type, a, b) ((type)(a) > (type)(b) ? (a) : (b))
#define PAGE_SIZE 4096UL

static long compaction(bool sysctl_compaction_proactiveness, bool request,
                       bool reclaim, long timeout)
{
	const long default_timeout = 500;
	long poll = timeout;
#include "compact.h"
	return poll;
}

static unsigned huge(unsigned progress_max)
{
	unsigned policy = uke_mobile_flags();
#include "huge.h"
	return progress_max;
}

static unsigned swap_window(unsigned win, unsigned hits, unsigned long faddr)
{
	const unsigned long prev_faddr = 4 * PAGE_SIZE;
#include "swap.h"
	return win;
}

#define min_t(type, a, b) min((type)(a), (type)(b))
#define div64_u64(a, b) ((a) / (b))
#define SSC_GYRO 1
#define HCI_IBS_RX_ASLEEP 0
#define round_jiffies_relative(delay) rounded
typedef int64_t s64;
struct uke_ssc_attributes {
	unsigned int physical, stream_type, fifo_depth, rate_count;
	s64 rate[2];
};
struct buf { unsigned int watermark, length, batch_reads; };
struct channel { struct buf *buffer; };
struct kind { unsigned int kind; };
struct ssc_sensor {
	struct uke_ssc_attributes attributes;
	struct kind *description;
	struct channel *iio;
	bool ready, timestamp_at_acquisition;
};
static int uke_ssc_fixed(s64 freq, int scale, s64 *out)
{
	*out = freq * scale;
	return 0;
}
/* The fixture caps the numerator below 2^45 and rejects nonpositive rates. */
#undef div_u64
#define div_u64(x,y) ((s64)((x) / (y)))
#include "batch.h"

static unsigned long ibs(bool board, bool single, unsigned int rx, unsigned int delay,
			 unsigned long rounded)
{
	struct { bool uke_ibs; unsigned int rx_ibs_state, tx_idle_delay; } bt = { board, rx, delay };
	__typeof__(bt) *qca = &bt;
	unsigned long idle_delay = msecs_to_jiffies(delay);
#include "ibs.h"
	return idle_delay;
}

static void radio(bool deep)
{
	struct buf b = { 4, 16, 1 };
	struct channel iio = { &b };
	struct kind sensor = { SSC_GYRO };
	struct ssc_sensor s = { { 1, 0, 32, 2, { 50, 200 } }, &sensor, &iio, true, true };
	unsigned long delay = IBS_HOST_TX_IDLE_TIMEOUT_MS;

	assert(ibs(true, true, 0, delay, 1800) == (deep ? 1800 : delay));
	assert(ibs(true, true, 0, delay, 2200) == delay);
	assert(ibs(false, true, 0, delay, 1800) == delay);
	assert(ibs(true, false, 0, delay, 1800) == delay);
	assert(ibs(true, true, 1, delay, 1800) == delay);
	assert(ibs(true, true, 0, 1900, 1800) == 1900);

	assert(ssc_mobile_period(&s) == (deep ? 15000U : 0));
	b.watermark = 16;
	assert(ssc_mobile_period(&s) == (deep ? 50000U : 0));
	for (unsigned w = 1; w <= 32; ++w) {
		b.watermark = w;
		for (unsigned f = 0; f <= 32; ++f) {
			s.attributes.fifo_depth = f;
			unsigned period = ssc_mobile_period(&s);
			assert(ssc_batch_check(&s, period) == 0);
			if (!deep || w < 2 || f < 2)
				assert(!period);
			else
				assert(period == min(50000U, (min(min(f, w), b.length) - 1) * 5000U));
		}
	}
	s.attributes.fifo_depth = 16;
	s.timestamp_at_acquisition = false;
	assert(!ssc_mobile_period(&s));
	s.timestamp_at_acquisition = true;
	b.batch_reads = 0;
	assert(!ssc_mobile_period(&s));
	b.batch_reads = 1;
	s.attributes.rate[1] = 0;
	assert(!ssc_mobile_period(&s));
}

static void budgets(bool deep, bool input)
{
	radio(deep);
	assert(compaction(false, false, false, 500) == MAX_SCHEDULE_TIMEOUT);
	assert(compaction(true, false, false, 500) == (deep ? 4000 : 500));
	assert(compaction(true, true, false, 500) == 500);
	assert(compaction(true, false, true, 500) == 500);
	assert(compaction(true, false, false, 30000) == 30000);
	assert(huge(1) == 1);
	assert(huge(512) == 512);
	assert(huge(513) == (deep || input ? 512 : 513));
	assert(huge(4096) == (deep || input ? 2048 : 4096));
	assert(swap_window(1, 0, 20 * PAGE_SIZE) == 1);
	assert(swap_window(8, 0, 20 * PAGE_SIZE) == (deep ? 1 : 8));
	assert(swap_window(8, 1, 20 * PAGE_SIZE) == 8);
	assert(swap_window(8, 0, 3 * PAGE_SIZE) == 8);
	assert(swap_window(8, 0, 5 * PAGE_SIZE) == 8);
}

static void intervals(void)
{
	mobile = (struct mobile_state){ .enabled = true, .irq = -1 };
	now = pressure = 0;
	profile = UKE_BALANCED;
	uke_mobile_event(UKE_M_LID, true);
	step(120000);
	assert(!fast_flags);
	uke_mobile_event(UKE_M_LID, false);
	uke_mobile_event(UKE_M_DISPLAY, true);
	uke_mobile_event(UKE_M_CHARGING, true);
	step(6000);
	assert((mobile.policy & 255) == 15);
	uke_mobile_event(UKE_M_BATTERY_FAULT, true);
	assert(fast_flags & UKE_M_LIMITED);
	uke_mobile_event(UKE_M_BATTERY_FAULT, false);
	uke_mobile_event(UKE_M_GAME, true);
	assert((mobile.policy & 255) == 14 && !(fast_flags & UKE_M_QUIET));
	uke_mobile_event(UKE_M_DISPLAY, false);
	step(14999);
	assert(!(fast_flags & UKE_M_DOZE));
	step(1);
	assert((fast_flags & UKE_M_DOZE) && !(fast_flags & UKE_M_DEEP));
	step(105000);
	assert(fast_flags & UKE_M_DEEP);
	for (int i = 0; i < 4; ++i) {
		u64 due = mobile.next_window;
		u32 period = i == 0 ? 2 * INTERVAL_MS : 4 * INTERVAL_MS;

		/* Time alone never starts maintenance, even after a missed opportunity. */
		step(due - now + 3000);
		assert((fast_flags & UKE_M_DEEP) && !(fast_flags & UKE_M_MAINT));
		uke_mobile_resume(0, 5, true, -1);
		assert(!(fast_flags & UKE_M_MAINT));
		step(2000);
		uke_mobile_resume(2000000000ULL, 5, false, 17);
		assert(fast_flags & UKE_M_MAINT);
		assert(mobile.next_window == now + period);
		step(7999);
		assert(fast_flags & UKE_M_MAINT);
		step(1);
		assert(fast_flags & UKE_M_DEEP);
	}
	assert(mobile.resumes == 4 && mobile.time_ms[13] == 32000);
	uke_mobile_event(UKE_M_EXTERNAL, true);
	step(3600000);
	uke_mobile_resume(3600000000000ULL, 5, false, 18);
	assert(mobile.resumes == 4 && (fast_flags & UKE_M_GUARD));
	puts("PASS mobile panel guards, charging, game and natural 15/30/60/60 minute windows");
}

int main(void)
{
	ready = true;
	mobile.enabled = true;
	uke_mobile_event(UKE_M_DISPLAY, true);
	step(6000);
	assert(fast_flags & UKE_M_QUIET);
	uke_mobile_event(UKE_M_PEN, true);
	assert(fast_flags == UKE_M_INPUT);
	budgets(false, true);
	step(400);
	uke_mobile_event(UKE_M_DOCK, true);
	assert((mobile.policy & 255) == 5);
	uke_mobile_event(UKE_M_FOLDED, true);
	uke_mobile_event(UKE_M_LID, true);
	assert(!(fast_flags & UKE_M_DOZE));
	uke_mobile_event(UKE_M_DISPLAY, false);
	step(4999);
	assert(!(fast_flags & UKE_M_DOZE));
	step(1);
	assert((fast_flags & UKE_M_DOZE) && !(fast_flags & UKE_M_DEEP));
	step(115000);
	assert(fast_flags & UKE_M_DEEP);
	budgets(true, false);
	for (int i = 0; i < 4; i++) {
		uke_mobile_resume(100000, 200000, false, 17);
		assert(mobile.retry_until == (i ? now + (1000U << (i - 1)) : 0));
	}
	assert(mobile.storms == 1);
	step(4000);
	assert(!mobile.retry_until);
	for (int i = 0; i < 50; i++)
		uke_mobile_resume(0, 100, true, -1);
	assert(mobile.retry_until == now + 64000);
	now += 900000;
	uke_mobile_resume(900000000000ULL, 100, false, 18);
	assert(mobile.resumes == 1 && fast_flags == UKE_M_MAINT);
	budgets(false, false);
	assert(mobile.time_ms[11] == 115000 && mobile.time_ms[12] == 904000);
	step(8000);
	assert(fast_flags & UKE_M_DEEP);
	for (int i = 0; i <= UKE_M_EXTERNAL; i++) {
		uke_mobile_event(i, true);
		uke_mobile_event(i, true);
		uke_mobile_event(i, false);
		assert(fast_flags & UKE_M_GUARD);
		uke_mobile_event(i, false);
		assert(!(fast_flags & UKE_M_GUARD));
	}
	uke_mobile_event(UKE_M_AUDIO, false);
	assert(mobile.ignored_stops == 1);
	step(120000);
	assert(fast_flags & UKE_M_DEEP);
	pressure = 1;
	uke_mobile_event(UKE_M_DISPLAY, true);
	assert(fast_flags & UKE_M_LIMITED);
	step(1000);
	pressure = 0;
	uke_mobile_event(UKE_M_TOUCH, true);
	assert(fast_flags == UKE_M_INPUT);
	uke_mobile_event(UKE_M_DISPLAY, false);
	profile = UKE_PERFORMANCE;
	step(120000);
	assert((fast_flags & UKE_M_DEEP) && !(fast_flags & UKE_M_QUIET));
	budgets(false, false);
	assert(mobile.events[UKE_M_COMPACT_DELAY] == 1);
	assert(mobile.events[UKE_M_THP_LIMIT] == 4);
	assert(mobile.events[UKE_M_SWAP_LIMIT] == 1);
	u32 rand = 2345;
	for (int i = 0; i < 100000; ++i) {
		rand = rand * 1664525U + 1013904223U;
		profile = rand % 3;
		uke_mobile_event((rand >> 8) % UKE_M_EVENTS, rand & 1);
		step((rand >> 16) % 15001);
	}
	assert(notices > 0);
	intervals();
	puts("PASS mobile Bluetooth IBS and 4224 FIFO/watermark cases");
	puts("PASS mobile MM decisions and counters for active, deep, maintenance and performance");
	puts("PASS mobile policy, exact residency, nested streams, retry cap, 100000 event sequences");
	return 0;
}
