// SPDX-License-Identifier: GPL-2.0-only
/* Exercise driver mapping and release with a process-private DMA fixture. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint64_t phys_addr_t;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define IS_ALIGNED(x, a) (!((x) & ((a) - 1)))
enum {
	SZ_4K = 4096, SZ_8K = 8192, SZ_1M = 1048576, EVA_POOL_SIZE = 4 * SZ_1M,
	UKE_EVA_CDSP_BYTES = 3 * SZ_1M, IOMMU_READ = 1, IOMMU_WRITE = 2,
	IOMMU_CACHE = 4, IOMMU_MMIO = 8, POOL = 0x40000000
};
#include "mappings.inc"
struct device_node { int unused; };
struct device { struct device_node *of_node; };
struct iommu_domain { struct { u32 aperture_end; } geometry; };
struct reserved_mem { u32 base, size; };
struct scatterlist { phys_addr_t phys; unsigned length; };
struct sg_table { unsigned orig_nents; struct scatterlist *sgl; };
struct uke_eva_dma {
	struct device *pool_device, *eva;
	void *local_ipc, *arp, *dsp, *host;
	phys_addr_t ipc_phys, ipc_dma;
	unsigned fw_mapped, fw_unmapped;
	bool firmware_visible, ipcc_mapped, dsp_mapped, backing_valid, pool_attached;
	struct iommu_domain *fw_domain;
	struct sg_table backing;
};
static struct device_node fixture_node;
static struct device fixture_dev = {&fixture_node};
static struct reserved_mem reserved = {0x82600000, SZ_1M};
static struct scatterlist sg;
static struct iommu_domain domain;
static bool coherent, allocated, fragment, partial, invalid_dt, local;
static int fail, bad_page, mapped, queries, freed;
#define device_iommu_capable(d,c) (coherent)
#define of_find_node_by_path(n) (&fixture_node)
#define of_reserved_mem_lookup(n) (&reserved)
#define of_property_present(n,p) ((n) == &fixture_node)
#define of_node_put(n) ((void)(n))
#define of_property_count_u32_elems(n,p) 3
#define dev_err_probe(d,e,...) (e)
#define dev_err_ratelimited(...) ((void)0)
#define sg_phys(s) ((s)->phys)
#define sg_free_table(t) ((void)(t))
#define dma_get_sgtable(d,t,p,i,n) ((t)->orig_nents = 1 + fragment, (t)->sgl = &sg, 0)
#define dma_alloc_coherent(d,n,h,g) (assert((d) == &fixture_dev && (n) == SZ_1M && !allocated), allocated = true, &sg)
#define dma_free_coherent(d,n,p,h) do { assert(!mapped && allocated && (p) == &sg); allocated = false; freed++; } while (0)
#define dma_unmap_resource(...) assert(0)
#define dma_unmap_sgtable(...) assert(0)
#define eva_dma_free_dme_pair(q) assert(!mapped)
#define eva_dma_free_dme_persist(q) assert(!mapped)
#define of_reserved_mem_device_release(...) assert(0)
#define iommu_map(d,i,p,b,f,g) map(i,p,b,f)
static int of_property_read_u32_array(struct device_node *n, const char *key, u32 *out, int count)
{
	assert(n == &fixture_node && count == 3);
	for (unsigned i = 0; i < ARRAY_SIZE(eva_fw_mappings); i++) {
		const struct eva_fw_mapping *m = eva_fw_mappings + i;

		if (!strcmp(key, m->property)) {
			out[0] = m->iova;
			out[1] = m->bytes;
			out[2] = m->phys ^ invalid_dt;
			return 0;
		}
	}
	return -ENOENT;
}
static int map(u32 iova, phys_addr_t phys, unsigned bytes, int prot)
{
	const struct eva_fw_mapping *m = &eva_fw_mappings[mapped];

	assert(iova == m->iova && bytes == m->bytes);
	assert(phys == (!mapped && local ? sg.phys : m->phys));
	assert(prot == (3 | (mapped ? IOMMU_MMIO : local ? IOMMU_CACHE : 0)));
	if (mapped == fail)
		return -ENOMEM;
	mapped++;
	return 0;
}
static phys_addr_t iommu_iova_to_phys(struct iommu_domain *d, u32 iova)
{
	u32 off = iova - eva_fw_mappings[0].iova;

	assert(d == &domain && mapped == 1 && off == queries * SZ_4K);
	return sg.phys + off + (queries++ == bad_page);
}
static size_t iommu_unmap(struct iommu_domain *d, u32 iova, size_t bytes)
{
	const struct eva_fw_mapping *m = &eva_fw_mappings[mapped - 1];

	assert(d == &domain && mapped > 0 && iova + bytes == m->iova + m->bytes);
	if (mapped == 1 && partial)
		return SZ_4K;
	mapped--;
	return bytes;
}
#include "driver.inc"

int main(void)
{
	struct uke_eva_dma q = {};

	sg = (struct scatterlist){POOL + 3 * SZ_1M, SZ_1M};
	assert(eva_dma_local_ipc(&q, POOL, POOL) == -EOPNOTSUPP && !allocated);
	coherent = true;
	for (int i = -1; i <= 5; i++) {
		q.pool_device = q.eva = &fixture_dev;
		sg.phys = POOL + i * SZ_1M;
		assert(eva_dma_local_ipc(&q, POOL, POOL) == (i == 3 ? 0 : -ERANGE));
		assert(!uke_eva_dma_release(&q, false) && !allocated);
	}
	for (int test = 0; test < 3; test++) {
		q.pool_device = q.eva = &fixture_dev;
		sg.phys = POOL + 3 * SZ_1M - (test == 0);
		sg.length = SZ_1M - (test == 1);
		fragment = test == 2;
		assert(eva_dma_local_ipc(&q, POOL, POOL) == -ERANGE);
		assert(!uke_eva_dma_release(&q, false) && !allocated);
	}
	fragment = false;
	for (int i = -7; i < 256; i++) {
		int before = freed;

		q.pool_device = q.eva = &fixture_dev;
		local = i != -7;
		fail = i >= -4 && i < 0 ? i + 4 : -1;
		invalid_dt = i == -5;
		bad_page = i;
		queries = 0;
		if (local)
			assert(!eva_dma_local_ipc(&q, POOL, POOL));
		int ret = eva_dma_map_firmware(&q, &domain);
		assert(ret == (i >= 0 ? -EIO : invalid_dt ? -EINVAL : fail >= 0 ? -ENOMEM : 0));
		if (!ret) {
			q.firmware_visible = true;
			assert(uke_eva_dma_release(&q, false) == -EBUSY && mapped == 4);
			if (local) {
				assert(queries == 256);
				partial = true;
				assert(uke_eva_dma_release(&q, true) == -EIO && allocated && mapped == 1);
				partial = false;
			}
		}
		assert(!uke_eva_dma_release(&q, true) && !allocated && !mapped);
		assert(freed == before + local);
	}
	puts("EVA private pool, shared mapping, 256 translation failures and unmap retries passed");
}
