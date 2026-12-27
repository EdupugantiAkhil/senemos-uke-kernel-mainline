// SPDX-License-Identifier: GPL-2.0-only
/* Minimal DMA-BUF exporter and coherent allocator for the PC motion replay. */
#define FMODE_READ 1
#define DMA_TO_DEVICE 1
#define DMA_RESV_USAGE_WRITE 2
#define SZ_4K 4096U
#define IS_ALIGNED(v, a) (!((v) & ((a) - 1)))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
typedef u64 dma_addr_t;
struct scatterlist { u64 addr; u32 len; };
struct sg_table { struct scatterlist sg[2]; unsigned int nents; };
#define sg_dma_address(s) ((s)->addr)
#define sg_dma_len(s) ((s)->len)
#define for_each_sgtable_dma_sg(t, s, i) \
	for ((i) = 0, (s) = (t)->sg; (i) < (t)->nents; (i)++, (s)++)
struct dma_resv {
	unsigned tries, checks, deny_try, deny_check;
	bool locked;
};
struct dma_buf_attachment { struct dma_buf *dmabuf; };
struct dma_buf {
	struct file *file;
	struct dma_resv *resv;
	size_t size;
	struct sg_table table;
	struct dma_buf_attachment link;
	unsigned int refs;
	int error;
	bool attached, mapped, dynamic;
};
static struct dma_buf exports[2];
static struct dma_resv reservations[2];
static struct file files[2];
#include "pair.inc"
struct uke_eva_dma {
	struct device *eva;
	void *local_ipc;
	bool firmware_visible;
	unsigned int allocations, fail_alloc;
	struct uke_eva_dme_dma_pair dme_pair;
};

static bool dma_resv_trylock(struct dma_resv *r)
{
	assert(!r->locked);
	r->locked = ++r->tries != r->deny_try;
	return r->locked;
}
static void dma_resv_unlock(struct dma_resv *r)
{
	assert(r->locked);
	r->locked = false;
}
static bool dma_resv_test_signaled(struct dma_resv *r, int usage)
{
	assert(usage == DMA_RESV_USAGE_WRITE);
	if (r->tries && r->checks < 3)
		assert(r->locked);
	return ++r->checks != r->deny_check;
}
static bool dma_buf_is_dynamic(struct dma_buf *b) { return b->dynamic; }
static struct dma_buf *dma_buf_get(int fd)
{
	if ((unsigned)fd >= ARRAY_SIZE(exports))
		return ERR_PTR(-EBADF);
	exports[fd].refs++;
	return &exports[fd];
}
static void get_dma_buf(struct dma_buf *b) { assert(b->refs == 2); b->refs++; }
static void dma_buf_put(struct dma_buf *b)
{
	assert(b->refs > 1 && !b->resv->locked);
	b->refs--;
}
static struct dma_buf_attachment *dma_buf_attach(struct dma_buf *b, struct device *d)
{
	assert(d && !b->attached && !b->resv->locked);
	if (b->error == -EIO)
		return ERR_PTR(-EIO);
	b->attached = true;
	b->link.dmabuf = b;
	return &b->link;
}
static void dma_buf_detach(struct dma_buf *b, struct dma_buf_attachment *a)
{
	assert(!b->resv->locked && b->attached && !b->mapped && &b->link == a);
	b->attached = false;
}
static struct sg_table *dma_buf_map_attachment(struct dma_buf_attachment *a, int dir)
{
	struct dma_buf *b = a->dmabuf;
	assert(b->attached && !b->mapped && b->resv->locked && dir == DMA_TO_DEVICE);
	if (b->error == -ENOMEM)
		return ERR_PTR(-ENOMEM);
	b->mapped = true;
	return &b->table;
}
static void dma_buf_unmap_attachment_unlocked(struct dma_buf_attachment *a,
					      struct sg_table *sgt, int dir)
{
	struct dma_buf *b = a->dmabuf;
	assert(b->attached && b->mapped && &b->table == sgt && dir == DMA_TO_DEVICE);
	assert(!reservations[0].locked && !reservations[1].locked);
	b->mapped = false;
}
static int eva_dma_alloc_region(struct uke_eva_dma *queues,
				struct uke_eva_dme_dma_region *region, u32 bytes)
{
	if (queues->fail_alloc && queues->allocations + 1 == queues->fail_alloc)
		return -ENOMEM;

	region->cpu = calloc(1, bytes);
	if (!region->cpu)
		return -ENOMEM;
	region->bytes = bytes;
	region->iova = UKE_EVA_IOVA_START + queues->allocations * 0x10000;
	++queues->allocations;
	return 0;
}

static void eva_dma_free_region(struct uke_eva_dma *queues,
				struct uke_eva_dme_dma_region *region)
{
	if (region->cpu) {
		free(region->cpu);
		assert(queues->allocations);
		--queues->allocations;
	}
	*region = (struct uke_eva_dme_dma_region) { 0 };
}
#include "imports.inc"

static void check_shared(struct uke_eva_dma *q, const struct uke_eva_dme_buffer *b,
			 int i, u32 bytes)
{
	assert(q->allocations == 6 && q->firmware_visible);
	for (int j = 0; j < 2; ++j) {
		assert(exports[j].refs == 3 && exports[j].mapped && reservations[j].locked);
		assert(reservations[j].checks == 3);
	}
	assert(b[UKE_EVA_DME_SOURCE_SLOT].iova == exports[i].table.sg[0].addr);
	assert(b[UKE_EVA_DME_SOURCE_SLOT].bytes == bytes);
	assert(b[UKE_EVA_DME_REFERENCE_SLOT].iova == (i ? exports[0].table.sg[0].addr : 0));
	assert(b[UKE_EVA_DME_FIRST_SOURCE_SLOT].iova == exports[0].table.sg[0].addr);
}
