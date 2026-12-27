// SPDX-License-Identifier: GPL-2.0-only
/* Replay application requests and coherent-buffer contents with no device. */
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <linux/uke-eva.h>
#include "uke-eva-hfi.h"

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
struct page;
#include "types.inc"

_Static_assert(sizeof(struct uke_eva_motion) == 120, "motion ABI");
_Static_assert(__builtin_offsetof(struct uke_eva_motion, matrix) == 48, "output");
#define UKE_EVA_DME_PAIR_FRAMES 2
#define PAGE_SHIFT 12
#define PAGE_SIZE (1UL << PAGE_SHIFT)
#define offset_in_page(n) ((n) & (PAGE_SIZE - 1))
#define DIV_ROUND_UP(x, y) (((x) + (y) - 1) / (y))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a,b) ((a) < (b) ? (a) : (b))
#define BIT(n) (1U << (n))
#define U32_MAX UINT32_MAX
#define __force
#define __iomem
#define __user
#define FMODE_WRITE 2
#define SYSTEM_RUNNING 1
struct device { void *driver; };
struct file { struct device *private_data; unsigned f_mode; };
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
#include "pc-eva-import.h"
struct sm7675_eva_native {
	struct uke_eva_dma dma;
	int link;
#else
struct image { struct { u8 *cpu; } source; };
struct sm7675_eva_native {
	struct {
		void *local_ipc;
		struct {
			struct image images[2];
			struct { u8 *cpu; } stats;
		} dme_pair;
	} dma;
#endif
	bool held, link_initialized;
	int init_result, stop_result;
};
static struct {int driver;} sm7675_eva_driver;
static struct device device = { &sm7675_eva_driver.driver };
static struct file file = { &device, FMODE_WRITE };
static struct sm7675_eva_native eva;
static struct uke_eva_motion request;
static int pins, calls, system_state, submitted, starts, finishes;
static bool fault, locked, owned, privileged, compat;
static u8 *source[2];
static struct uke_eva_dme_nv12_layout layout;
enum failure {
	NONE, NOMEM, PARTIAL, PIN_ERROR, COPY_IN, COPY_OUT, UNBOUND, BUSY, NO_REF,
	START, ACK, OPEN, CONFIG, ALLOC, RUN, FRAME0, FRAME1, STOP, CLOSE,
	NO_DATA, BAD_DOMAIN, NAN_CELL, ZERO_DIV, SHUTDOWN, FAULT_AT_STOP, FAULT_AT_UNPIN
};
static enum failure fail;
#define capable(x) privileged
#define qcom_uke_eva_faulted() fault
#define in_compat_syscall() compat
#define u64_to_user_ptr(x) ((void *)(uintptr_t)(x))
#define access_ok(p,n) ((uintptr_t)(p) < UINTPTR_MAX - (n))
#define copy_from_user(dst, src, n) (fail == COPY_IN ? 1 : (memcpy(dst,src,n),0))
#define copy_to_user(dst, src, n) (fail == COPY_OUT ? 1 : (memcpy(dst,src,n),0))
#define kvmalloc_array(n,s,f) (fail == NOMEM ? NULL : calloc(n,s))
#define kvfree free
#define kmalloc(n,f) malloc(n)
#define kfree free
#define memcpy_from_page(d,p,o,n) memcpy(d,(u8 *)(p)+(o),n)

static int pin_user_pages_fast(unsigned long addr, int count, int flags, struct page **pages)
{
	assert(!owned && !locked && !flags);
	if (++calls == 2 && fail == PIN_ERROR)
		return -EFAULT;
	if (fail == PARTIAL)
		count--;
	for (int i = 0; i < count; i++)
		pages[i] = (struct page *)((addr & ~(PAGE_SIZE - 1)) + i * PAGE_SIZE);
	pins += count;
	return count;
}

static void unpin_user_pages(struct page **pages, unsigned int count)
{
	assert(!owned && !locked && pages && count <= pins);
	pins -= count;
	if (fail == FAULT_AT_UNPIN)
		fault = true;
}

#define device_lock(d) do { assert(!locked); locked = true; } while (0)
#define device_unlock(d) do { assert(locked && !owned); locked = false; } while (0)
static struct sm7675_eva_native *dev_get_drvdata(struct device *dev) { assert(dev == &device); return &eva; }
#define device_is_bound(d) (fail != UNBOUND)
#define mutex_trylock(m) (fail == BUSY ? false : (owned = true))
#define mutex_unlock(m) do { assert(owned); owned = false; } while (0)
#define lockdep_assert_held(m) assert(locked && owned)
#define try_module_get(m) (fail != NO_REF)
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
static unsigned powered;
#define uke_eva_pas_stage_image(p) (assert(owned && eva->held), starts++, fail == START ? -EIO : 0)
#define uke_eva_dma_prepare(q,d,p,l) ((q)->eva = (d), (q)->local_ipc = (l) ? (d) : NULL, 0)
#define uke_eva_vpu5_init(...) 0
#define eva_ipc_start(...) 0
#define uke_eva_power_on(...) (powered++,0)
#define uke_eva_vpu5_arm_irqs(...) 0
#define uke_eva_vpu5_start(...) (eva->dma.firmware_visible = true,0)
#define dev_err_ratelimited(...) ((void)0)
#include "start.inc"
#else
#define sm7675_eva_start(d,e,s,l) (assert(owned && (e)->held && (s) && (l)), starts++, fail == START ? -EIO : 0)
#endif
#define eva_ipc_ack(d,p) (fail == ACK ? -ENOLINK : 0)
#define get_random_u32() 42
#define uke_eva_vpu5_open_session(l,c) (fail == OPEN ? -EREMOTEIO : 0)
#define uke_eva_vpu5_configure_dme(l,p,n) (assert(uke_eva_hfi_get((p)+0x2c) == request.width && \
				uke_eva_hfi_get((p)+0x30) == request.height), fail == CONFIG ? -EIO : 0)
#define sm7675_eva_test_images(p,l) assert(0)
#define uke_eva_vpu5_start_dme(l) (fail == RUN ? -EIO : 0)
#define uke_eva_vpu5_submit_dme(l,b) submit(b)
#define uke_eva_vpu5_stop_dme(l) (fail == STOP ? -ETIMEDOUT : 0)
#define uke_eva_vpu5_close_session(l) (fail == CLOSE ? -EREMOTEIO : 0)

#ifndef UKE_EVA_ESTIMATE_MOTION_DMABUF
#define uke_eva_dma_dme_pair_frame(d,i,b) (assert((i) == submitted && sizeof(b)),0)
static u8 raw[1024];
static int allocate(u32 bytes)
{
	assert(bytes == layout.total_bytes);
	if (fail == ALLOC)
		return -ENOMEM;
	for (int i = 0; i < 2; i++) {
		eva.dma.dme_pair.images[i].source.cpu = malloc(bytes);
		memset(eva.dma.dme_pair.images[i].source.cpu, 0xff, bytes);
	}
	eva.dma.dme_pair.stats.cpu = raw;
	return 0;
}
#define uke_eva_dma_prepare_dme_pair(d,n) allocate(n)
#endif

static int submit(const struct uke_eva_dme_buffer *b)
{
	u32 pixels = request.width * request.height;
	int i = submitted++;
	u8 *data = eva.dma.dme_pair.images[i].source.cpu;
	u8 *src = (void *)(uintptr_t)request.frame[i];
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
	u8 *raw = eva.dma.dme_pair.stats.cpu;
	if (eva.dma.dme_pair.images[i].attachment) {
		check_shared(&eva.dma, b, i, layout.total_bytes);
		assert(!data && !pins && !calls);
		goto finish;
	}
#endif

	assert(!memcmp(data, src, pixels));
	assert(!memcmp(data + layout.y_bytes, src + pixels, pixels / 2));
	for (u32 j = pixels; j < layout.y_bytes; j++)
		assert(data[j] == 16);
	for (u32 j = pixels / 2; j < layout.uv_bytes; j++)
		assert(data[layout.y_bytes + j] == 128);
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
finish:
#endif
	if (fail == (i ? FRAME1 : FRAME0))
		return -EIO;
	memset(raw, 0, UKE_EVA_DME_STATS_BYTES);
	uke_eva_hfi_put(raw + 0xe8, i && fail != NO_DATA);
	uke_eva_hfi_put(raw + 0xe0, fail == BAD_DOMAIN ? 0 : request.width);
	uke_eva_hfi_put(raw + 0xe4, request.height);
	for (int k = 0; k < 9; k += 4)
		uke_eva_hfi_put(raw + 0x48 + k * 8 + 4, k == 8 && fail == ZERO_DIV ? 0x80000000 : 0x3ff00000);
	if (fail == NAN_CELL)
		uke_eva_hfi_put(raw + 0x48 + 12, 0x7ff80000);
	return 0;
}

static void sm7675_eva_finish(struct sm7675_eva_native *e)
{
	assert(owned && e->held);
	finishes++;
	if (fail == FAULT_AT_STOP)
		fault = true;
	if (fail == SHUTDOWN) {
		e->stop_result = -ETIMEDOUT;
		return;
	}
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
	eva_dma_free_dme_pair(&e->dma);
	assert(!e->dma.allocations);
#else
	for (int i = 0; i < 2; i++) {
		free(e->dma.dme_pair.images[i].source.cpu);
		e->dma.dme_pair.images[i].source.cpu = NULL;
	}
#endif
	e->held = false;
}
#include "motion.inc"

static void init(u32 w, u32 h)
{
	assert(!pins && !owned && !locked && starts == finishes);
	assert(!uke_eva_dme_nv12_layout(w, h, &layout));
	request = (struct uke_eva_motion){ .width = w, .height = h, .frame_bytes = w*h*3/2 };
	for (int i = 0; i < 2; i++) {
		free(source[i]);
		assert(!posix_memalign((void **)&source[i], PAGE_SIZE, request.frame_bytes + PAGE_SIZE));
		request.frame[i] = (uintptr_t)source[i] + (i ? PAGE_SIZE-1 : 53);
		for (u32 j = 0; j < request.frame_bytes + PAGE_SIZE; j++)
			source[i][j] = (j * 97 + i * 59) >> 2;
	}
	compat = fault = false;
	privileged = true;
	system_state = SYSTEM_RUNNING;
	calls = submitted = 0;
	eva = (struct sm7675_eva_native){ };
	fail = NONE;
}

static void run(int expected)
{
	struct uke_eva_motion before = request;
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
	eva.dma.fail_alloc = fail == ALLOC ? 1 : 0;
#endif
	int rc = sm7675_eva_motion_ioctl(&file, UKE_EVA_ESTIMATE_MOTION, (unsigned long)&request);

	assert(!pins && !owned && !locked && starts == finishes);
	assert(rc == expected);
	if (rc) {
		assert(!memcmp(&before, &request, sizeof(request)));
	} else {
		assert(submitted == 2 && request.flags == 1 && request.domain_width == request.width);
		assert(request.domain_height == request.height && !eva.held);
		assert(request.matrix[8] == 0x3ff0000000000000ULL);
	}
}

#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
#include "pc-eva-import-tests.h"
#endif

int main(void)
{
	static const int errors[] = {
		0, ENOMEM, EFAULT, EFAULT, EFAULT, EFAULT, ENODEV, EBUSY, EBUSY,
		EIO, ENOLINK, EREMOTEIO, EIO, ENOMEM, EIO, EIO, EIO, ETIMEDOUT, EREMOTEIO,
		ENODATA, ENODATA, EBADMSG, EBADMSG, ETIMEDOUT, EIO, EIO
	};
	init(640,480);
	assert(sm7675_eva_motion_ioctl(&file, 0, 0) == -ENOTTY);
	privileged = false;
	run(-EPERM);
	privileged = true;
	file.f_mode = 0;
	run(-EPERM);
	file.f_mode = FMODE_WRITE;
	fault = true;
	run(-EIO);
	fault = false;
	request.width++;
	run(-EOPNOTSUPP);
	request.width--;
	request.reserved = 1;
	run(-EINVAL);
	request.reserved = 0;
	request.reserved2 = 1;
	run(-EINVAL);
	request.reserved2 = 0;
	request.frame_bytes--;
	run(-EMSGSIZE);
	request.frame_bytes++;
	request.frame[1] = UINT64_MAX;
	run(-EFAULT);
	request.frame[1] = 0;
	run(-EFAULT);
	assert(!starts && !calls);
	init(640,480);
	compat = true;
	request.frame[0] = 1ULL << 34;
	run(-EFAULT);
	assert(!starts && !calls);
	init(640,480);
	eva.held = true;
	run(-EBUSY);
	eva.held = false;
	eva.link_initialized = true;
	run(-EBUSY);
	eva.link_initialized = false;
	system_state = 0;
	run(-EBUSY);
	assert(!starts);
	for (unsigned i = 0; i < ARRAY_SIZE(errors); i++) {
		init(640,480);
		fail = i;
		run(-errors[i]);
		if (i == SHUTDOWN) {
			assert(eva.held && eva.dma.dme_pair.images[0].source.cpu);
			run(-EBUSY);
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
			eva_dma_free_dme_pair(&eva.dma);
#else
			for (int j = 0; j < 2; j++)
				free(eva.dma.dme_pair.images[j].source.cpu);
#endif
		}
	}
	init(1280,720);
	run(0);
	init(1920,1080);
	run(0);
	init(3840,2160);
	run(0);
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
	check_imports();
#endif
	free(source[0]);
	free(source[1]);
	puts("EVA motion: four NV12 layouts, unaligned input, 25 failures and admission checks passed");
}
