// SPDX-License-Identifier: GPL-2.0-only
/* Drive the actual local SYNX callbacks with deterministic work and time. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <fastrpc.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef int atomic_t;
#define __maybe_unused
#define READ_ONCE(x) (x)
#define USER_PD 1
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define timer_container_of(o, p, m) container_of(p, typeof(*(o)), m)
#define atomic_read(p) (*(p))
#define atomic_xchg(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define atomic_cmpxchg(p, a, b) __sync_val_compare_and_swap(p, a, b)
#define schedule_work(w) assert(++(w)->calls == 1)
#define dma_fence_lock_irqsave(f, flags) do { flags = 1; assert(!(f)->lock++); } while (0)
#define dma_fence_unlock_irqrestore(f, flags) assert((flags) && --(f)->lock == 0)
#define dma_fence_test_signaled_flag(f) ((f)->signals)
#define dma_fence_set_error(f, e) do { assert((e) < 0); (f)->status = (e); } while (0)
#define dma_fence_signal_locked(f) assert((f)->lock && ++(f)->signals == 1)
#define dma_fence_remove_callback(f, cb) assert(++(f)->removed == 1)
#define dma_fence_get_status(f) ((f)->status)
#define dma_fence_put(f) do { if ((f) == output) assert(--file_refs == 0); else assert((f)->removed && ++(f)->puts == 1); } while (0)
#define timer_delete_sync(t) ((t)->deletes++)
#define down_write(p) assert(!(*(p))++)
#define up_write(p) assert(--(*(p)) == 0)
#define fastrpc_context_put(c) assert(--(c)->refs >= 0)
#define dma_wmb() (stores++)
#define dma_rmb() (loads++)
#define ktime_get_ns() 10
#define uke_fw_fastrpc_invoke(t, e, ...) assert((t) == 10 && ++accounted == 1)

struct dma_fence { const void *ops; int signals, status, lock, puts, removed; };
struct dma_fence_cb { int unused; };
struct work_struct { int calls; };
struct timer_list { int deletes; };
struct fastrpc_channel_ctx {
	struct fastrpc_invoke_ctx *ctx_idr;
	int synx_gate, rpdev, lock;
};
struct fastrpc_user {
	struct fastrpc_channel_ctx *cctx;
	struct fastrpc_invoke_ctx *pending;
	int closing, pd, poll_mode, sctx, uke_observe, lock;
};
struct fastrpc_invoke_ctx {
	struct fastrpc_channel_ctx *cctx;
	struct fastrpc_user *fl;
	struct fastrpc_synx *synx;
	struct work_struct put_work;
	int refs, retval, handle;
	u64 ctxid;
	struct { u64 ctx; } msg;
	bool is_work_done;
};

static int stores, loads, sends, accounted, send_error;
struct rpmsg_device { struct fastrpc_channel_ctx *dev; };
static int fastrpc_synx_ops, file_refs;
static struct dma_fence *output;

#define __user
#define IS_REACHABLE(opt) 1
#define get_user(fd, ptr) ((fd) = *(ptr), 0)
#define sync_file_get_fence(fd) ((fd) == 0 ? (++file_refs, output) : NULL)
#define rcu_access_pointer(x) (x)
#define list_for_each_entry(ctx, head, field) for ((ctx) = *(head); ctx; ctx = NULL)
#define spin_lock(l) assert(!(*(l))++)
#define spin_unlock(l) assert(--(*(l)) == 0)
#define spin_lock_irqsave(l, flags) do { flags = 1; spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, flags) do { assert(flags); spin_unlock(l); } while (0)
#define dev_get_drvdata(p) (*(p))
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)
#define complete(w) assert(0)
#define fastrpc_context_schedule_put_work(c) assert(0)
#define idr_find(idr, id) ((id) == 1 ? *(idr) : NULL)
#define smp_load_acquire(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define GENMASK(h, l) 0xff00UL
#define GENMASK_ULL(h, l) 0xffffffffffff0000ULL
#define FIELD_GET(mask, x) (((x) & (mask)) >> __builtin_ctzll(mask))
static int fastrpc_invoke_send(int session, struct fastrpc_invoke_ctx *ctx,
			      bool kernel, int handle);

#include "synx.inc"
static void replies(void)
{
	struct fastrpc_channel_ctx channel = { .rpdev = 1 };
	struct fastrpc_synx job = {};
	struct fastrpc_invoke_ctx ctx = { .synx = &job, .msg.ctx = 0x10101 };
	struct fastrpc_user owner = { .uke_observe = 1, .cctx = &channel, .pending = &ctx };
	struct fastrpc_user other = { .uke_observe = 1, .cctx = &channel };
	struct rpmsg_device device = { &channel };
	struct fastrpc_invoke_rsp rsp = { .ctx = 0x10101 };
	int fd = 0;

	channel.ctx_idr = &ctx;
	output = &job.fence;
	assert(fastrpc_synx_control(&owner, (char *)&fd, false) == -EINVAL);
	output->ops = &fastrpc_synx_ops;
	assert(fastrpc_synx_control(&owner, (char *)&fd, false) == FASTRPC_SYNX_ACTIVE);
	assert(fastrpc_synx_control(&other, (char *)&fd, true) == -ENOENT);
	assert(!fastrpc_synx_control(&owner, (char *)&fd, true));
	assert(fastrpc_synx_control(&owner, (char *)&fd, true) == -EALREADY);
	assert(job.cancelled && job.dispatch.calls == 1 && !file_refs);

	job = (struct fastrpc_synx){};
	output->ops = &fastrpc_synx_ops;
#define REPLY() fastrpc_rpmsg_callback(&device, &rsp, sizeof(rsp), NULL, 0)
	assert(!REPLY() && !ctx.put_work.calls);
	job.sent = true;
	assert(fastrpc_synx_control(&owner, (char *)&fd, true) == -EALREADY);
	assert(fastrpc_rpmsg_callback(&device, &rsp, sizeof(rsp) - 1, NULL, 0) == -EINVAL);
	rsp.ctx = FASTRPC_DSP_PD_NOTIFY_CTX;
	assert(!REPLY());
	rsp.ctx = 0x10201;
	assert(REPLY() == -ENOENT);
	rsp.ctx = 0x20101;
	assert(!REPLY());
	rsp.ctx = 0x10102;
	assert(!REPLY() && !ctx.put_work.calls);
	rsp.ctx = ctx.msg.ctx;
	rsp.retval = 42;
	assert(!REPLY() && ctx.put_work.calls == 1 && ctx.retval == -EREMOTEIO);
	rsp.retval = 0;
	assert(!REPLY() && ctx.put_work.calls == 1 && ctx.retval == -EREMOTEIO);
	fastrpc_synx_signal(&job, ctx.retval);
	assert(fastrpc_synx_control(&owner, (char *)&fd, false) == FASTRPC_SYNX_ERROR);
	assert(!channel.lock && !channel.synx_gate && !file_refs);
	output = NULL;
	puts("PASS local SYNX fd zero, session ownership, malformed, stale and duplicate replies");
}


static int fastrpc_invoke_send(int session, struct fastrpc_invoke_ctx *ctx,
			      bool kernel, int handle)
{
	assert(session && !kernel && handle == 21 && stores == 1 && ++sends == 1);
	assert(ctx->cctx->synx_gate && !ctx->synx->input);
	ctx->synx->sent = true;
	return send_error;
}

static void validate(void)
{
	struct fastrpc_invoke_fenced r = {
		.invoke = { .sc = 0x10100, .handle = 21 }, .fence_fd = -1, .timeout_ms = 1,
	};
	struct fastrpc_invoke_args a[2] = {
		{ .ptr = 1, .length = 1, .fd = 1 }, { .ptr = 2, .length = 1, .fd = 2 },
	};

	_Static_assert(sizeof(r) == 24 && _IOC_NR(FASTRPC_IOCTL_INVOKE_ASYNC) == 16, "ABI");
	assert(!fastrpc_synx_validate(&r, a));
#define REJECT(field, val) do { typeof(field) old = field; field = val; \
	assert(fastrpc_synx_validate(&r, a) == -EINVAL); field = old; } while (0)
	REJECT(r.invoke.handle, 20);
	REJECT(r.invoke.sc, 0x10000);
	REJECT(r.invoke.sc, 0x10101);
	REJECT(r.invoke.sc, 0x10110);
	REJECT(r.fence_fd, -2);
	REJECT(r.timeout_ms, 0);
	REJECT(r.timeout_ms, 10001);
	REJECT(a[0].fd, 0);
	REJECT(a[1].fd, -1);
	REJECT(a[1].attr, 1);
	REJECT(a[1].ptr, 0);
	REJECT(a[0].length, 0);
	REJECT(a[1].ptr, ULONG_MAX);
	REJECT(a[0].length, (u64)INT_MAX + 1);
	r.fence_fd = 0;
	r.timeout_ms = 10000;
	assert(!fastrpc_synx_validate(&r, a));
}

static void run(int mode, int outcome, bool late)
{
	struct fastrpc_channel_ctx channel = { .rpdev = 1 };
	struct fastrpc_user user = { .pd = USER_PD, .sctx = 1 };
	struct dma_fence input = { .status = 1 };
	struct fastrpc_synx job = { .input = &input };
	struct fastrpc_invoke_ctx ctx = {
		.cctx = &channel, .fl = &user, .synx = &job, .handle = 21, .refs = 2,
	};
	int error = 0;

	job.ctx = &ctx;
	stores = loads = sends = accounted = send_error = 0;
	switch (mode) {
	case 0:
		job.input = NULL;
		fastrpc_synx_queue(&job, 1);
		break;
	case 1:
		fastrpc_synx_ready(&input, &job.cb);
		fastrpc_synx_expire(&job.timer);
		break;
	case 2:
		fastrpc_synx_expire(&job.timer);
		fastrpc_synx_ready(&input, &job.cb);
		error = -ETIMEDOUT;
		break;
	case 3:
		input.status = error = -EIO;
		break;
	case 4:
		channel.rpdev = 0;
		error = -EPIPE;
		fastrpc_synx_abort(&ctx, error);
		break;
	case 5:
		user.closing = 1;
		error = -ECANCELED;
		fastrpc_synx_abort(&ctx, error);
		break;
	case 6:
		user.poll_mode = 1;
		error = -EOPNOTSUPP;
		break;
	case 7:
		send_error = error = -EBUSY;
		break;
	case 8:
		assert(!fastrpc_synx_cancel(&job));
		assert(fastrpc_synx_cancel(&job) == -EALREADY);
		error = -ECANCELED;
		break;
	}
	if (mode >= 3)
		fastrpc_synx_ready(&input, &job.cb);
	assert(job.dispatch.calls == 1 && !job.fence.signals && !sends);
	fastrpc_synx_dispatch(&job.dispatch);
	assert(input.puts == !!mode && ctx.refs == 1 && !channel.synx_gate);
	assert(sends == (!error || !!send_error) && stores == sends);
	if (!error) {
		assert(!ctx.put_work.calls && !job.fence.signals);
		assert(fastrpc_synx_cancel(&job) == -EALREADY);
		if (late) {
			fastrpc_synx_expire(&job.timer);
			assert(job.fence.status == -ETIMEDOUT && job.fence.signals == 1);
			assert(ctx.refs == 1 && !ctx.put_work.calls);
		}
		if (outcome == -EPIPE || outcome == -ECANCELED)
			fastrpc_synx_abort(&ctx, outcome);
		else
			fastrpc_synx_finish(&ctx, outcome);
		error = late ? -ETIMEDOUT : outcome;
	}
	fastrpc_synx_finish(&ctx, -EIO);
	fastrpc_synx_expire(&job.timer);
	assert(ctx.put_work.calls == 1 && ctx.refs == 1);
	fastrpc_context_put_wq(&ctx.put_work);
	assert(!ctx.refs && loads == 1 && accounted == 1 && job.timer.deletes == 2);
	assert(job.fence.signals == 1 && job.fence.status == error);
	assert(job.external == (mode == 3));
}

int main(void)
{
	int results[] = { 0, -EREMOTEIO, -ECANCELED, -EPIPE };

	validate();
	replies();
	assert(fastrpc_synx_state(0, false) == 1);
	assert(fastrpc_synx_state(1, false) == 2);
	assert(fastrpc_synx_state(-EREMOTEIO, false) == 3);
	assert(fastrpc_synx_state(-ECANCELED, false) == 4);
	assert(fastrpc_synx_state(-EPIPE, true) == 5);
	assert(fastrpc_synx_state(-EPIPE, false) == 6);
	assert(fastrpc_synx_state(-ETIMEDOUT, false) == 7);
	for (int mode = 0; mode < 9; mode++)
		for (int i = 0; i < 4; i++)
			for (int late = 0; late < 2; late++)
				run(mode, results[i], late);
	puts("PASS local SYNX validation and 72 dependency, timeout, reply and cleanup combinations");
}
