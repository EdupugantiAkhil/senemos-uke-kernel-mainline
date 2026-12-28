// SPDX-License-Identifier: GPL-2.0-only
/* Standalone host harness for the accounting functions in Linux 7.4. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bits.h"

typedef uint32_t u32;
typedef uint64_t u64;

struct psi_group_cpu {
	unsigned int tasks[NR_PSI_TASK_COUNTS];
	u32 state_mask;
	u64 state_start;
	u32 times[NR_PSI_STATES];
};

struct psi_group {
	struct psi_group *parent;
	struct psi_group_cpu pcpu[2];
	bool enabled;
	u32 rtpoll_states;
};

struct task_struct {
	int pid;
	const char *comm;
	int cpu;
	int psi_flags;
	bool in_iowait;
	bool in_memstall;
	bool on_cpu;
	unsigned int flags;
	struct {
		bool sched_delayed;
	} se;
};

struct rq { int cpu; };
struct rq_flags { int held; };

static struct psi_group psi_system, leaf, middle;
static struct task_struct task, idle;
static struct rq runqueues[2];
static struct task_struct *current[2];
static bool psi_disabled;
static int psi_bug;
static char warning[256];
static u64 now_ns;
static int locking;

#ifdef CONFIG_CGROUPS
static bool psi_cgroups_enabled = TEST_GROUPS;
#define task_dfl_cgroup(p) ((void)(p), &leaf)
#define cgroup_psi(cg) (cg)
#endif

#define BIT(n) (1U << (n))
#define unlikely(b) (b)
#define KERN_ERR ""
#define PF_WQ_WORKER BIT(5)
#define psi_avgs_work 1
#define wq_worker_last_func(p) 0
#define WARN_ON_ONCE(b) assert(!(b))
#define static_branch_likely(p) (*(p))
#define task_cpu(p) ((p)->cpu)
#define cpu_rq(cpu) (&runqueues[cpu])
#define cpu_curr(cpu) (current[cpu])
#define task_on_cpu(rq, p) ((p)->on_cpu)
#define cpu_clock(cpu) (now_ns)
#define per_cpu_ptr(arr, cpu) (&(arr)[cpu])
#define psi_write_begin(cpu) assert(!locking++)
#define psi_write_end(cpu) assert(!--locking)
#define lockdep_assert_rq_held(rq) assert(locking == 1)
#define delayed_work_pending(w) true
#define psi_schedule_rtpoll_work(g, t, w) assert(0)
#define schedule_delayed_work(w, f) assert(0)
#define printk_deferred(...) snprintf(warning, sizeof(warning), __VA_ARGS__)

static struct rq *__task_rq_lock(struct task_struct *p, struct rq_flags *rf)
{
	rf->held = 1;
	return cpu_rq(p->cpu);
}

static void __task_rq_unlock(struct rq *rq, struct task_struct *p,
			    struct rq_flags *rf)
{
	assert(rq == cpu_rq(p->cpu));
	assert(rf->held == 1);
	rf->held = 0;
}

#include "extracted.h"

enum route {
	IMMEDIATE, PICK_DELAYED, WAIT_INACTIVE, CHANGE_CLASS, REQUEUE,
	MIGRATE_DELAYED, ROUTES
};

static unsigned int trials, mismatches, exact, lost_io, lost_mem;
static bool old, proxy_old;

static void start(bool mem, bool io)
{
	assert(!locking);
	psi_system = (struct psi_group){ .enabled = true };
	middle = (struct psi_group){ .enabled = true, .parent = &psi_system };
	leaf = (struct psi_group){ .enabled = true, .parent = &middle };
	task = (struct task_struct){
		.pid = 1, .comm = "worker", .flags = PF_WQ_WORKER,
	};
	idle = (struct task_struct){ 0 };
	current[0] = current[1] = &idle;
	psi_bug = 0;
	warning[0] = 0;
	now_ns = 1;
	psi_enqueue(&task, ENQUEUE_INITIAL);
	psi_task_switch(&idle, &task, false);
	task.on_cpu = true;
	current[0] = &task;
	task.in_iowait = io;
	if (mem) {
		task.in_memstall = true;
		psi_task_change(&task, 0, TSK_MEMSTALL | TSK_MEMSTALL_RUNNING);
	}
	assert(!psi_bug);
}

static void check_flags(int expected)
{
	assert(task.psi_flags == expected);
	for_each_group(g, task_psi_group(&task)) {
		for (int c = 0; c < 2; ++c) {
			int flags = task.cpu == c ? expected : 0;

			for (int i = 0; i < NR_PSI_TASK_COUNTS; ++i)
				assert(g->pcpu[c].tasks[i] == !!(flags & BIT(i)));
			assert(!!(g->pcpu[c].state_mask & PSI_ONCPU) ==
			       !!(flags & TSK_ONCPU));
		}
	}
}

static void switch_out(bool sleep)
{
	psi_task_switch(&task, &idle, sleep);
	task.on_cpu = false;
	current[task.cpu] = &idle;
}

/* Detect both a lost task flag and a short pressure interval, even when
 * migrated wakeup or a memory-only sleep would produce no warning.
 */
static void run(enum route r, bool mem, bool io, bool migrate, bool save)
{
	int parked = (mem ? TSK_MEMSTALL : 0) | (io ? TSK_IOWAIT : 0);
	int running = TSK_RUNNING | (mem ? TSK_MEMSTALL_RUNNING : 0);
	bool forced = r == WAIT_INACTIVE || r == CHANGE_CLASS;
	bool premature = old && forced;
	int expected_io = io ? (premature ? 20 : 60) : 0;
	int expected_mem = mem ? (premature ? 29 : 69) : 0;

	start(mem, io);
	++trials;
	now_ns = 10;
	psi_dequeue(&task, DEQUEUE_SLEEP | DEQUEUE_NOCLOCK);
	task.se.sched_delayed = r != IMMEDIATE;
	switch_out(true);
	check_flags(parked);
	if (save) {
		psi_dequeue(&task, DEQUEUE_SAVE);
		psi_enqueue(&task, ENQUEUE_RESTORE);
		check_flags(parked);
	}
	now_ns = 30;
	switch (r) {
	case WAIT_INACTIVE:
		psi_dequeue(&task, DEQUEUE_SLEEP | DEQUEUE_DELAYED);
		break;
	case CHANGE_CLASS:
		psi_dequeue(&task, DEQUEUE_SLEEP | DEQUEUE_DELAYED | DEQUEUE_NOCLOCK);
		break;
	case MIGRATE_DELAYED:
		psi_dequeue(&task, DEQUEUE_MIGRATING);
		check_flags(0);
		task.cpu = 1;
		psi_enqueue(&task, ENQUEUE_MIGRATED);
		break;
	case PICK_DELAYED:
		/* pick_next_entity calls __dequeue_task directly. */
		break;
	default:
		break;
	}
	check_flags(premature ? 0 : parked);
	assert(!psi_bug);
	now_ns = 70;
	task.se.sched_delayed = false;
	if (migrate) {
		psi_ttwu_dequeue(&task);
		check_flags(0);
		task.cpu ^= 1;
		psi_enqueue(&task, ENQUEUE_WAKEUP | ENQUEUE_MIGRATED);
	} else {
		psi_enqueue(&task, r >= REQUEUE ? ENQUEUE_DELAYED : ENQUEUE_WAKEUP);
	}
	if (mem && (!premature || migrate))
		running |= TSK_MEMSTALL;
	check_flags(running);
	for_each_group(g, task_psi_group(&task)) {
		unsigned int io_ns = g->pcpu[0].times[PSI_IO_SOME] +
				     g->pcpu[1].times[PSI_IO_SOME];
		unsigned int mem_ns = g->pcpu[0].times[PSI_MEM_SOME] +
				      g->pcpu[1].times[PSI_MEM_SOME];

		assert(io_ns == (unsigned int)expected_io);
		assert(mem_ns == (unsigned int)expected_mem);
	}
	assert(psi_bug == (premature && io && !migrate));
	if (psi_bug) {
		++mismatches;
		assert(strstr(warning, "inconsistent task state!"));
		if (!mem) {
			assert(strstr(warning, "psi_flags=0 clear=1 set=4"));
			++exact;
		}
	}
	lost_io += io && expected_io < 60;
	lost_mem += mem && expected_mem < 69;
	if (!premature || !parked) {
		task.in_iowait = false;
		idle.cpu = task.cpu;
		psi_task_switch(&idle, &task, false);
		current[task.cpu] = &task;
		task.on_cpu = true;
		if (mem) {
			task.in_memstall = false;
			psi_task_change(&task, TSK_MEMSTALL | TSK_MEMSTALL_RUNNING, 0);
		}
		check_flags(TSK_ONCPU | TSK_RUNNING);
		assert(!psi_bug);
	}
}

/*
 * A mutex_lock_io() donor is still runnable from the perspective of PSI
 * after the first context switch. It can migrate before block_task()
 * deactivates it. On this path there is no following switch to finish PSI.
 */
static void run_proxy(bool mem, bool io, bool migrate, bool delayed,
		      bool migrate_donor)
{
	int running = TSK_RUNNING | (mem ? TSK_MEMSTALL_RUNNING : 0);
	int donor = running | (mem ? TSK_MEMSTALL : 0);
	int parked = (mem ? TSK_MEMSTALL : 0) | (io ? TSK_IOWAIT : 0);
	int expected_io = io && !proxy_old ? 40 : 0;
	int expected_mem = mem ? (proxy_old ? 29 : 69) : 0;

	start(mem, io);
	++trials;
	now_ns = 10;
	switch_out(false);
	check_flags(donor);
	if (migrate_donor) {
		now_ns = 20;
		psi_dequeue(&task, DEQUEUE_NOCLOCK);
		check_flags(0);
		task.cpu = 1;
		psi_enqueue(&task, ENQUEUE_MIGRATED);
		check_flags(donor);
	}
	now_ns = 30;
	psi_dequeue(&task, DEQUEUE_SLEEP | DEQUEUE_NOCLOCK);
	check_flags(proxy_old ? 0 : parked);
	if (delayed) {
		task.se.sched_delayed = true;
		now_ns = 50;
		psi_dequeue(&task, DEQUEUE_SLEEP | DEQUEUE_DELAYED);
		task.se.sched_delayed = false;
		check_flags(proxy_old ? 0 : parked);
	}
	assert(!psi_bug);
	now_ns = 70;
	if (migrate) {
		psi_ttwu_dequeue(&task);
		check_flags(0);
		task.cpu ^= 1;
		psi_enqueue(&task, ENQUEUE_WAKEUP | ENQUEUE_MIGRATED);
	} else {
		psi_enqueue(&task, ENQUEUE_WAKEUP);
	}
	if (mem && (!proxy_old || migrate))
		running |= TSK_MEMSTALL;
	check_flags(running);
	for_each_group(g, task_psi_group(&task)) {
		unsigned int io_ns = g->pcpu[0].times[PSI_IO_SOME] +
				     g->pcpu[1].times[PSI_IO_SOME];
		unsigned int mem_ns = g->pcpu[0].times[PSI_MEM_SOME] +
				      g->pcpu[1].times[PSI_MEM_SOME];

		assert(io_ns == (unsigned int)expected_io);
		assert(mem_ns == (unsigned int)expected_mem);
	}
	assert(psi_bug == (proxy_old && io && !migrate));
	if (psi_bug) {
		++mismatches;
		assert(strstr(warning, "inconsistent task state!"));
		if (!mem) {
			assert(strstr(warning, "psi_flags=0 clear=1 set=4"));
			++exact;
		}
	}
	lost_io += io && expected_io < 40;
	lost_mem += mem && expected_mem < 69;
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	old = !strcmp(argv[1], "regression");
	proxy_old = strcmp(argv[1], "correct");
	for (enum route r = IMMEDIATE; r < ROUTES; ++r) {
		for (int i = 0; i < 16; ++i) {
			if (r >= REQUEUE && (i & 4))
				continue;
			run(r, i & 1, i & 2, i & 4, i & 8);
		}
	}
	for (int i = 0; i < 32; ++i)
		run_proxy(i & 1, i & 2, i & 4, i & 8, i & 16);
	assert(trials == 112);
	assert(mismatches == (old + proxy_old) * 8U);
	assert(exact == (old + proxy_old) * 4U);
	assert(lost_io == (old + proxy_old) * 16U);
	assert(lost_mem == (old + proxy_old) * 16U);

	/* Proxy execution without a subsequent switch must still clear
	 * TSK_RUNNING. Also keep the diagnostic for invalid transitions.
	 */
	start(false, false);
	switch_out(false);
	check_flags(TSK_RUNNING);
	psi_dequeue(&task, DEQUEUE_SLEEP);
	check_flags(0);
	psi_enqueue(&task, ENQUEUE_WAKEUP);
	check_flags(TSK_RUNNING);
	assert(!psi_bug);
	psi_task_change(&task, TSK_IOWAIT, 0);
	assert(psi_bug && strstr(warning, "inconsistent task state!"));
	printf("groups=%s trials=%u inconsistent=%u signature=%u short_io=%u short_mem=%u proxy=ok diagnostic=ok\n",
	       task_psi_group(&task) == &leaf ? "three" : "one",
	       trials, mismatches, exact, lost_io, lost_mem);
	return 0;
}
