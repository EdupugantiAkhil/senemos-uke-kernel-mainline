// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include "include/uapi/misc/fastrpc.h"
#define __user
#define IS_REACHABLE(v) 1
struct fastrpc_user {int u;};
struct dma_fence { int done; };
struct sync_file { void *file; };
static struct dma_fence out;
static struct sync_file sync_out;
static int rpc, failures, fdval, stage, dropped, nreleased;
static int get_unused_fd_flags(int flags)
{
	assert(flags == O_CLOEXEC && stage++ == 0);
	return fdval;
}
static int fastrpc_invoke(struct fastrpc_user *user,char *arg,bool fenced)
{
	assert(stage++ == 1 && fenced && !user && !arg);
	return rpc;
}
static int ktime_get(void) { assert(stage++ == 2); return 23; }
static struct dma_fence *dma_fence_allocate_private_stub(int when)
{
	assert(!rpc && when == 23 && stage++ == 3);
	out.done = 1;
	return (failures == 1) ? NULL : &out;
}
static struct sync_file *sync_file_create(struct dma_fence *f)
{
	assert(stage++ == 4 && f == &out && f->done);
	sync_out.file = &out;
	return (failures == 2) ? NULL : &sync_out;
}
static void dma_fence_put(struct dma_fence *f)
{
	assert(f == &out && ++dropped == 1 && stage++ == 5);
}
static void fd_install(int fd,void *file)
{
	assert(fd == fdval && file == &out && stage++ == 6 && !rpc && !failures);
}
static void put_unused_fd(int fd)
{
	assert(fd == fdval && ++nreleased == 1 && (rpc || failures));
}
struct camss_video {bool ife860_ubwc, ipp_reset_failed;};
struct csid_device;
struct ops {int (*reset)(struct csid_device *);};
struct res {const struct ops *hw_ops;};
struct csid_device {int stream_lock,irq,active_ports,reg_update;const struct res *res;};
#define lockdep_assert_held(x) assert(*(x))
static int reset_ret, drains, resets;
static int reset(struct csid_device *c)
{
	assert(!c->active_ports && drains == 1 && ++resets == 1);
	return reset_ret;
}
static void synchronize_irq(int irq) { assert(irq == 4361); ++drains; }
#include "functions.inc"
int main(void)
{
	const struct ops ops = {reset};
	const struct res res = {&ops};
	int cases = 0, icases = 0;
	int results[] = {0,1,55,-EINTR,-512,-ETIMEDOUT,-EIO,-EINVAL,-EPIPE,-EFAULT,-EOPNOTSUPP,-EBUSY};
	int fds[] = {-EMFILE,0,5,100};
	assert(_IOC_NR(FASTRPC_IOCTL_INVOKE_COMPLETE) == 15);
	assert(_IOC_SIZE(FASTRPC_IOCTL_INVOKE_COMPLETE) == sizeof(struct fastrpc_invoke_fenced));
	assert(FASTRPC_IOCTL_INVOKE_FENCED != FASTRPC_IOCTL_INVOKE_COMPLETE);
	for (int i = 0; i < 4; i++)
	for (unsigned j = 0; j < sizeof(results)/sizeof(*results); j++)
	for (failures = 0; failures < 3; failures++) {
		rpc = results[j]; fdval = fds[i]; stage = dropped = nreleased = 0;
		int ret=fastrpc_invoke_complete(NULL,NULL);
		if (fdval < 0) assert(ret == fdval && stage == 1 && !nreleased);
		else if (rpc) assert(ret == (rpc > 0 ? -EREMOTEIO : rpc) && stage == 2 && nreleased == 1);
		else if (failures) assert(ret == -ENOMEM && nreleased == 1 && dropped == (failures == 2));
		else assert(ret == fdval && !nreleased && stage == 7 && dropped == 1);
		cases++;
	}
	for (int path = 0; path < 2; path++)
	for (int null = 0; null < 2; null++)
	for (int ports = 0; ports < 8; ports++)
	for (int fail = 0; fail < 2; fail++) {
		struct csid_device c={1,4361,ports,255,&res};
		struct camss_video v={path,0};
		int master=path && !null && !ports;
		reset_ret=fail ? -EIO : 0;
		resets = drains = 0;
		video_drain_ipp(&v,null?NULL:&c);
		assert(resets == master && drains == (master ? 2 : (path && !null)));
		assert(v.ipp_reset_failed == (master && fail));
		assert(c.reg_update == (master && !fail ? 0 : 255));
		icases++;
	}
	printf("RPC %d and IPP %d cases passed\n",cases,icases);
}
