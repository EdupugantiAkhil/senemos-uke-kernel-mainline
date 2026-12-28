// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <libfdt.h>
#define UKE_INIT
#include "admit.h"

static _Alignas(8) char blob[2097152], work[sizeof(blob)];
static const char *path = "/soc/ufshc@1d84000";

static void fixture(void)
{
	int soc, gic, its, ufs, smmu;
	fdt32_t reg[] = {cpu_to_fdt32(0x17140000), cpu_to_fdt32(0x20000)};
	fdt32_t spi[] = {0, cpu_to_fdt32(0x109), cpu_to_fdt32(4)};
	fdt32_t iommu[] = {cpu_to_fdt32(2), cpu_to_fdt32(0x60), 0};
	fdt32_t parent[] = {cpu_to_fdt32(1), cpu_to_fdt32(0x60)};

	assert(!fdt_create_empty_tree(blob, sizeof(blob)));
	soc = fdt_add_subnode(blob, 0, "soc");
	gic = fdt_add_subnode(blob, soc, "interrupt-controller@17100000");
	its = fdt_add_subnode(blob, gic, "msi-controller@17140000");
	assert(!fdt_setprop_u32(blob, its, "phandle", 1));
	assert(!fdt_setprop_string(blob, its, "compatible", "arm,gic-v3-its"));
	assert(!fdt_setprop(blob, its, "reg", reg, sizeof(reg)));
	assert(!fdt_setprop_u32(blob, its, "#msi-cells", 1));
	assert(!fdt_setprop_empty(blob, its, "msi-controller"));
	smmu = fdt_add_subnode(blob, soc, "apps-smmu@15000000");
	assert(!fdt_setprop_u32(blob, smmu, "phandle", 2));
	assert(!fdt_setprop_u32(blob, smmu, "#iommu-cells", 2));
	ufs = fdt_add_subnode(blob, soc, "ufshc@1d84000");
	assert(!fdt_setprop(blob, ufs, "msi-parent", parent, sizeof(parent)));
	assert(!fdt_setprop(blob, ufs, "iommus", iommu, sizeof(iommu)));
	assert(!fdt_setprop(blob, ufs, "interrupts", spi, sizeof(spi)));
}

static void exercise_providers(void)
{
	static const struct {
		const char *name;
		unsigned int sid;
	} clients[] = {
		{ "ssusb@a600000", 0x40 }, { "qcom,gpi-dma@a00000", 0xb6 },
		{ "qcom,qupv3_0_geni_se@ac0000", 0xa3 },
		{ "qcom,qupv3_1_geni_se@8c0000", 0x423 },
		{ "qcom,gpi-dma@800000", 0x436 }, { "qcom,wcn6750", 0x1400 },
	};
	fdt32_t *spec;
	int soc, other, smmu;

	assert(!fdt_open_into(blob, work, sizeof(work)));
	soc = fdt_path_offset(work, "/soc");
	for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
		int node = fdt_add_subnode(work, soc, clients[i].name);
		fdt32_t cells[] = { cpu_to_fdt32(2), cpu_to_fdt32(clients[i].sid),
				    cpu_to_fdt32(clients[i].sid == 0x1400) };

		assert(!fdt_setprop(work, node, "iommus", cells, sizeof(cells)));
	}
	other = fdt_add_subnode(work, soc, "other-iommu");
	assert(!fdt_setprop_u32(work, other, "phandle", 3));
	assert(!fdt_setprop_u32(work, other, "#iommu-cells", 2));
	assert(!uke_scope_smmu_clients(work));
	assert(uke_ufs_has_esi(work));

	/* The later graph check must reject the wrong provider independently. */
	spec = fdt_getprop_w(work, fdt_path_offset(work, path), "iommus", NULL);
	assert(spec && fdt_node_offset_by_phandle(work, 3) == other);
	spec[0] = cpu_to_fdt32(3);
	assert(uke_scope_smmu_clients(work) == -FDT_ERR_BADVALUE);
	assert(!uke_ufs_has_esi(work));
	spec[0] = cpu_to_fdt32(2);
	assert(uke_ufs_has_esi(work));

	smmu = fdt_node_offset_by_phandle(work, 2);
	assert(!fdt_setprop_u32(work, smmu, "#iommu-cells", 1));
	assert(!uke_ufs_has_esi(work));
	assert(!fdt_setprop_u32(work, smmu, "#iommu-cells", 2));
	assert(!fdt_setprop_string(work, smmu, "status", "disabled"));
	assert(!uke_ufs_has_esi(work));
	assert(!fdt_setprop_string(work, smmu, "status", "okay"));
	assert(uke_ufs_has_esi(work));
	assert(!fdt_check_full(work, sizeof(work)));
	puts("PASS independent UFS and SMMU checks, provider identity, cells and status");
}

static void exercise_tree(void)
{
	assert(uke_ufs_has_esi(blob));
	for (int i = 0; i < 11; i++) {
		assert(!fdt_open_into(blob, work, sizeof(work)));
		int u = fdt_path_offset(work, path);
		fdt32_t *m = fdt_getprop_w(work, u, "msi-parent", NULL);
		int its = fdt_node_offset_by_phandle(work, fdt32_to_cpu(m[0]));

		switch (i) {
		case 0: m[1] = cpu_to_fdt32(0x61); break;
		case 1: m[0] = 0; break;
		case 2: assert(!fdt_delprop(work, u, "msi-parent")); break;
		case 3: assert(!fdt_setprop_u32(work, u, "msi-parent", 1)); break;
		case 4: assert(!fdt_setprop_string(work, its, "status", "disabled")); break;
		case 5: assert(!fdt_setprop_u32(work, its, "#msi-cells", 2)); break;
		case 6: assert(!fdt_delprop(work, its, "msi-controller")); break;
		case 7: assert(!fdt_setprop_u32(work, its, "reg", 0)); break;
		case 8: assert(!fdt_setprop_u32(work, u, "iommus", 0)); break;
		case 9: assert(!fdt_delprop(work, u, "interrupts")); break;
		case 10: assert(!fdt_setprop_string(work, its, "compatible", "other")); break;
		}
		assert(!uke_ufs_has_esi(work));
		assert(!uke_delete_optional(work, path, "msi-parent"));
		assert(!fdt_getprop(work, fdt_path_offset(work, path), "msi-parent", NULL));
		assert(!fdt_check_full(work, sizeof(work)));
	}
}

struct ufs_qcom_host { bool esi_enabled, mcq_uke_sqd; int esi_msg; struct { int major; } hw_ver; };
struct ufs_hba { int nr_hw_queues, nr_queues[1]; };
struct ufs_qcom_irq { int irq, idx; struct ufs_hba *hba; };
static struct ufs_qcom_host mock_host;
static struct ufs_qcom_irq slots[32];
static bool uke_esi, parent;
static int fail, vectors, live, enables, restores, frees;
#define ufshcd_get_variant(h) (&mock_host)
#define of_property_present(n,p) parent
#define HCTX_TYPE_POLL 0
#define dev_warn(...) ((void)0)
#define platform_device_msi_init_and_alloc_irqs(d,n,f) (fail == -2 ? -ENOSPC : (vectors = (n), 0))
#define platform_device_msi_free_irqs_all(d) (assert(!live), vectors = 0)
#define devm_kzalloc_objs(d,o,n) (fail == -3 ? NULL : slots)
#define devm_kfree(d,q) (frees++)
#define msi_get_virq(d,i) (assert((i) < vectors), 100 + (i))
#define devm_request_irq(d,i,f,g,s,q) (assert((i) == 100 + live && (q)->idx == live), fail == live ? -EBUSY : (live++, 0))
#define devm_free_irq(d,i,q) (assert((q)->irq == (i)), live--)
#define ufshcd_mcq_config_esi(h,m) (restores++)
#define ufshcd_rmwl(...) ((void)0)
#define ufshcd_mcq_enable_esi(h) (enables++)
#include "setup.h"

int main(int argc, char **argv)
{
	struct ufs_hba h = {10, {2}};

	fixture();
	exercise_tree();
	exercise_providers();
	if (argc == 2) {
		FILE *file = fopen(argv[1], "rb");
		assert(file);
		size_t n = fread(blob, 1, sizeof(blob), file);
		assert(feof(file) && !ferror(file) && !fdt_check_full(blob, n));
		fclose(file);
		exercise_tree();
		puts("PASS supplied FDT and 11 route mutations");
	}
	mock_host.mcq_uke_sqd = true;
	mock_host.hw_ver.major = 6;
	parent = true;
	assert(ufs_qcom_config_esi(&h) == -EOPNOTSUPP);
	uke_esi = true;
	parent = false;
	assert(ufs_qcom_config_esi(&h) == -EOPNOTSUPP);
	parent = true;
	h.nr_hw_queues = 2;
	assert(ufs_qcom_config_esi(&h) == -EINVAL);
	h.nr_hw_queues = MAX_ESI_VEC + 3;
	assert(ufs_qcom_config_esi(&h) == -EINVAL);
	h.nr_hw_queues = 10;
	for (fail = -3; fail < 8; fail++) {
		if (fail == -1)
			continue;
		assert(ufs_qcom_config_esi(&h) == (fail == -3 ? -ENOMEM : fail == -2 ? -ENOSPC : -EBUSY));
		assert(!mock_host.esi_enabled && !vectors && !live && !enables);
	}
	assert(frees == 8);
	assert(!ufs_qcom_config_esi(&h) && vectors == 8 && live == 8 && enables == 1);
	assert(!ufs_qcom_config_esi(&h) && restores == 1 && live == 8 && enables == 2);
	puts("PASS UFS ESI route, opt-in, limits, IRQ unwind, poll exclusion and restore");
}
