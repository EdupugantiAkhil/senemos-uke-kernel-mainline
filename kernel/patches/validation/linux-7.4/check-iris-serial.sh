#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
ulimit -c 0
iris=$(realpath -e "${1:?Linux tree required}/drivers/media/platform/qcom/iris")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/linux"
printf '#define NSEC_PER_MSEC 1000000ULL\n' >"$tmp/linux/time64.h"
printf '#include <stdbool.h>\n#include <stdint.h>\ntypedef uint64_t u64;\n' >"$tmp/linux/types.h"
# Compile the actual sampler, clock aggregation and expiry work against host stubs.
{
    cat <<'C'
#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include "iris_power.h"

#define MS(n) ((n) * NSEC_PER_MSEC)
#define PM_QOS_DEFAULT_VALUE (-1)
#define IRIS_CORE_INIT 1
#define IRIS_INST_STREAMING 1
#define DIV_ROUND_UP(n,d) (((n) + (d) - 1) / (d))
#define v4l2_m2m_num_src_bufs_ready(c) ((c)->inputs)
#define v4l2_m2m_num_dst_bufs_ready(c) ((c)->targets)
static const int sm7675_data;
struct v4l2_m2m_ctx { unsigned int inputs, targets; };
struct v4l2_pix_format_mplane { unsigned int width, height; };
struct v4l2_format { struct { struct v4l2_pix_format_mplane pix_mp; } fmt; };
#define max(a,b) ((a) > (b) ? (a) : (b))
#define max_t(t,a,b) max((t)(a), (t)(b))
#define container_of(p,t,f) ((t *)((char *)(p) - offsetof(t, f)))
#define list_for_each_entry(i,h,f) for ((i) = *(h); (i); (i) = (i)->f)
#define nsecs_to_jiffies(n) ((n) / NSEC_PER_MSEC)
#define system_percpu_wq NULL

struct work_struct { unsigned long delay; };
struct delayed_work { struct work_struct work; };
struct iris_core {
	const int *iris_platform_data;
	struct iris_inst *instances;
	bool serial_boost, removing, lock;
	int cpu_latency_req, state;
	struct delayed_work cpu_latency_release;
	struct { u64 clk_freq; } power;
	void *dev;
};
struct iris_inst {
	struct v4l2_m2m_ctx *m2m_ctx;
	struct v4l2_format *fmt_src;
	int state;
	struct iris_core *core;
	struct iris_inst *list;
	struct iris_serial_load serial;
	u64 serial_until_ns, max_input_data_size;
	struct { u64 min_freq; } power;
};

static u64 now, rate;
static int votes, timers, error, active, refs;
static u64 ktime_get_boottime_ns(void) { return now; }
static void mutex_lock(bool *lock) { assert(!*lock); *lock = true; }
static void lockdep_assert_held(bool *lock) { assert(*lock); }
static void mutex_unlock(bool *lock) { assert(*lock); *lock = false; }
static void cpu_latency_qos_update_request(int *req, int v) { *req = v; votes++; }
static void cancel_delayed_work(struct delayed_work *w) { w->work.delay = ULONG_MAX; }
static void mod_delayed_work(void *q, struct delayed_work *w, unsigned long d)
{
	assert(!q);
	w->work.delay = d;
	timers++;
}
static int iris_opp_set_rate(void *dev, u64 freq)
{
	assert(!dev);
	if (!error)
		rate = freq;
	return error;
}
static int pm_runtime_get_if_active(void *dev) { assert(!dev); refs += active; return active; }
static void pm_runtime_put_autosuspend(void *dev) { assert(!dev && refs == 1); refs--; }
C
    sed -n '/^#define NUM_MBS_PER_FRAME/,+1p' "$iris/iris_utils.h"
    sed -n '/^static void iris_vdec_track_serial_load(/,/^}/p' "$iris/iris_vdec.c"
    sed -n '/^#define IRIS_SERIAL_CPU_LATENCY_US/,/^static u64 iris_serial_decoder_rate/{/^static u64 iris_serial_decoder_rate/!p;}' "$iris/iris_power.c"
    sed -n '/^static void iris_release_cpu_latency(/,/^}/p' "$iris/iris_power.c"
    cat <<'C'
static void sample(struct iris_serial_load *s, unsigned int busy)
{
	iris_serial_complete(s, now + MS(busy));
	now += MS(100);
	iris_serial_input(s, now, 1, true);
}

static void eligibility(void)
{
	struct iris_core core = {0};
	struct v4l2_m2m_ctx ctx = { .inputs = 1, .targets = 1 };
	struct v4l2_format fmt = { .fmt.pix_mp = { 2560, 1440 } };
	struct iris_inst inst = { .core = &core, .fmt_src = &fmt, .m2m_ctx = &ctx,
				  .state = IRIS_INST_STREAMING };

	iris_vdec_track_serial_load(&inst, MS(1));
	assert(!inst.serial.window_ns);
	core.iris_platform_data = &sm7675_data;
	inst.state = 0;
	iris_vdec_track_serial_load(&inst, MS(2));
	assert(!inst.serial.window_ns);
	inst.state = IRIS_INST_STREAMING;
	iris_vdec_track_serial_load(&inst, MS(3));
	assert(inst.serial.start_ns == MS(3));
	fmt.fmt.pix_mp = (struct v4l2_pix_format_mplane){ 3840, 2160 };
	iris_vdec_track_serial_load(&inst, MS(4));
	assert(!inst.serial.window_ns);
	fmt.fmt.pix_mp = (struct v4l2_pix_format_mplane){ 1920, 1080 };
	ctx.targets = 0;
	iris_vdec_track_serial_load(&inst, MS(5));
	assert(inst.serial.input_ns == MS(5) && !inst.serial.start_ns);
}

static void sampling(void)
{
	struct iris_serial_load s = {0};

	now = MS(1);
	iris_serial_input(&s, now, 1, false);
	iris_serial_target(&s, now + MS(90));
	iris_serial_target(&s, now + MS(94));
	iris_serial_complete(&s, now + MS(98));
	assert(s.busy_ns == MS(8));
	now += MS(100);
	iris_serial_input(&s, now, 1, true);
	assert(!s.saturated);
	sample(&s, 75);
	assert(!s.saturated);
	sample(&s, 76);
	assert(s.saturated);
	sample(&s, 37);
	assert(s.saturated);
	sample(&s, 38);
	sample(&s, 37);
	assert(s.saturated);
	sample(&s, 37);
	assert(!s.saturated);
	sample(&s, 90);
	iris_serial_input(&s, ++now, 2, true);
	assert(!s.saturated && !s.input_ns);
	iris_serial_input(&s, ++now, 1, true);
	iris_serial_input(&s, ++now, 1, true);
	assert(!s.window_ns && !s.input_ns);
	iris_serial_input(&s, ++now, 1, true);
	sample(&s, 90);
	iris_serial_complete(&s, now + MS(300));
	assert(!s.busy_ns);
	now += MS(300);
	iris_serial_input(&s, now, 1, true);
	assert(!s.saturated && !s.quiet);
}

static void sessions(void)
{
	struct iris_core core = { .state = IRIS_CORE_INIT };
	struct iris_inst b = { .core = &core, .max_input_data_size = 1, .power.min_freq = 20 };
	struct iris_inst a = { .core = &core, .max_input_data_size = 1, .power.min_freq = 30,
			       .list = &b };
	struct work_struct *timer = &core.cpu_latency_release.work;

	core.instances = &a;
	iris_serial_input(&a.serial, ++now, 1, true);
	assert(!iris_set_clocks(&a) && rate == 50 && !votes);
	sample(&a.serial, 80);
	assert(!iris_set_clocks(&a) && rate == ULONG_MAX && core.power.clk_freq == 50);
	assert(core.cpu_latency_req == 100 && timer->delay == 300);
	iris_serial_input(&b.serial, ++now, 1, true);
	sample(&b.serial, 85);
	assert(!iris_set_clocks(&b) && votes == 1 && timers == 1);
	iris_serial_stop(&a);
	assert(!timer->delay);
	iris_release_cpu_latency(timer);
	assert(core.serial_boost && timer->delay == 300);
	now += MS(299);
	iris_release_cpu_latency(timer);
	assert(core.serial_boost && timer->delay == 1);
	active = 1;
	now += MS(1);
	iris_release_cpu_latency(timer);
	assert(!core.serial_boost && core.cpu_latency_req == PM_QOS_DEFAULT_VALUE);
	assert(rate == 50 && votes == 2 && !refs);

	iris_serial_input(&a.serial, ++now, 1, true);
	sample(&a.serial, 91);
	error = -1;
	assert(iris_set_clocks(&a) == -1 && !core.serial_boost);
	error = 0;
	assert(!iris_set_clocks(&a) && core.serial_boost);
	active = 0;
	iris_serial_stop(&a);
	iris_release_cpu_latency(timer);
	assert(!core.serial_boost && !refs && rate == ULONG_MAX);
	iris_serial_input(&a.serial, ++now, 1, true);
	sample(&a.serial, 90);
	assert(!iris_set_clocks(&a) && core.serial_boost);
	mutex_lock(&core.lock);
	iris_serial_suspend(&core);
	mutex_unlock(&core.lock);
	assert(!core.serial_boost && !a.serial_until_ns && !b.serial_until_ns);
	core.removing = true;
	assert(!iris_set_clocks(&a) && !core.serial_boost && !core.lock);
}

int main(void)
{
	eligibility();
	sampling();
	sessions();
	puts("PASS Iris serial sampling, peer clocks, QoS expiry and teardown");
	return 0;
}
C
} >"$tmp/test.c"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=undefined \
    -fsanitize-undefined-trap-on-error -I"$tmp" -I"$iris" "$tmp/test.c" -o "$tmp/test"
"$tmp/test"
