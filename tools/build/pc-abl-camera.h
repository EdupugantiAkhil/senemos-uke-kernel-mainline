// SPDX-License-Identifier: GPL-2.0-only
/* PC replay only. Verify fitted resources without creating any native nodes. */
typedef uint64_t u64;
#define U32_MAX UINT32_MAX
#include "camera-profiles.h"

#define JPEG "/soc/qcom,jpegenc0@ac2a000"
#define JDMA "/soc/qcom,jpegdma0@ac2b000"
#define ICP "/soc/qcom,icp@ac00000"
#define BPS "/soc/qcom,bps@ac2c000"
#define IPE "/soc/qcom,ipe0@ac42000"
#define SFE0 "/soc/qcom,sfe0@ac9e000"
#define SFE1 "/soc/qcom,sfe1@aca6000"
#define CRE "/soc/qcom,cre@acfc000"
#define IPCLITE "/soc/ipclite"
#define SYNC_RAM "/reserved-memory/global_sync_region@82600000"
#define EVA "/soc/qcom,cvp@ab00000"
#define EVA_RAM "/reserved-memory/cvp_region@9919c000"
#define CONTEXT "/soc/qcom,cam_smmu/msm_cam_smmu_"
#define ICP_MAP CONTEXT "icp/iova-mem-map/"
#define ICP_SYNC ICP_MAP "iova-mem-region-fwuncached-region/iova-mem-region-global-sync-region"
#define ICP_LOCK ICP_MAP "iova-mem-device-region/iova-mem-region-synx-hwmutex"
#define ICP_RAM "/reserved-memory/camera_region@9b300000"
#define CPAS_PORT UKE_CAMSS_CPAS "/camera-bus-nodes/level3-nodes/level3-nrt"
#define AXI "/qcom,axi-port-mnoc"
#define TOP "/soc/qcom,gdsc@adf32bc"
#define BYTES(n, key, v) uke_front_bytes(fdt, n, key, v, sizeof(v))

static const struct {
	const char *path, *supply, *domain;
	u32 base, size, irq, clocks[7], nclocks;
	u32 index, extra[4], nextra;
	const char *second_supply, *second_domain;
} engines[] = {
	{ JPEG, "gdsc-supply", TOP, 0xac2a000, 0x1000, 372,
	  { CAM_CC_JPEG_CLK_SRC, CAM_CC_JPEG_CLK }, 2 },
	{ JDMA, "gdsc-supply", TOP, 0xac2b000, 0x1000, 475,
	  { CAM_CC_JPEG_CLK_SRC, CAM_CC_JPEG_CLK }, 2 },
	{ ICP, "gdsc-supply", TOP, 0xac01000, 0x1000, 463,
	  { CAM_CC_ICP_AHB_CLK, CAM_CC_ICP_CLK_SRC, CAM_CC_ICP_CLK,
	    CAM_CC_QDSS_DEBUG_XO_CLK }, 4, .extra = { 0xac04000, 0x1000 }, .nextra = 2 },
	{ BPS, "bps-vdd-supply", "/soc/qcom,gdsc@adf0004", 0xac2c000, 0xb000, 0,
	  { CAM_CC_BPS_AHB_CLK, CAM_CC_BPS_FAST_AHB_CLK, CAM_CC_BPS_CLK_SRC,
	    CAM_CC_BPS_CLK, CAM_CC_CPAS_BPS_CLK }, 5 },
	{ IPE, "ipe0-vdd-supply", "/soc/qcom,gdsc@adf0080", 0xac42000, 0x18000, 0,
	  { CAM_CC_IPE_NPS_AHB_CLK, CAM_CC_IPE_NPS_FAST_AHB_CLK,
	    CAM_CC_IPE_PPS_FAST_AHB_CLK, CAM_CC_IPE_NPS_CLK_SRC, CAM_CC_IPE_NPS_CLK,
	    CAM_CC_IPE_PPS_CLK, CAM_CC_CPAS_IPE_NPS_CLK }, 7 },
	{ SFE0, "gdsc-supply", TOP, 0xac9e000, 0x8000, 436,
	  { CAM_CC_SFE_0_FAST_AHB_CLK, CAM_CC_SFE_0_CLK_SRC,
	    CAM_CC_SFE_0_CLK, CAM_CC_CPAS_SFE_0_CLK }, 4,
	  .second_supply = "sfe0-supply", .second_domain = "/soc/qcom,gdsc@adf3058" },
	{ SFE1, "gdsc-supply", TOP, 0xaca6000, 0x8000, 433,
	  { CAM_CC_SFE_1_FAST_AHB_CLK, CAM_CC_SFE_1_CLK_SRC,
	    CAM_CC_SFE_1_CLK, CAM_CC_CPAS_SFE_1_CLK }, 4, .index = 1,
	  .second_supply = "sfe1-supply", .second_domain = "/soc/qcom,gdsc@adf30a8" },
	{ CRE, "gdsc-supply", TOP, 0xacfc000, 0x200, 263,
	  { CAM_CC_CRE_AHB_CLK, CAM_CC_CRE_CLK_SRC, CAM_CC_CRE_CLK, CAM_CC_CPAS_CRE_CLK }, 4,
	  .extra = { 0xacfc400, 0xb0, 0xacfc700, 0x300 }, .nextra = 4 },
};

/* PIDs belong to each engine's bus. They are not SMMU stream IDs. */
static bool camera_engine_ids(const void *fdt)
{
	static const struct {
		const char *path, *compat;
		u32 pid[4], count;
	} expected[] = {
		{ JPEG, "qcom,cam_jpeg_enc_780", { 17, 19 }, 2 },
		{ JDMA, "qcom,cam_jpeg_dma_780", { 16, 18 }, 2 },
		{ ICP, "qcom,cam-icp_v2_1", { 11 }, 1 },
		{ BPS, "qcom,cam-bps880", { 6, 30 }, 2 },
		{ IPE, "qcom,cam-ipe680", { 15, 14, 13, 31 }, 4 },
		{ SFE0, "qcom,sfe860", { 11, 0 }, 2 },
		{ SFE1, "qcom,sfe860", { 12, 1 }, 2 },
		{ CRE, "qcom,cre", { 7, 31 }, 2 },
	};

	for (unsigned i = 0; i < ARRAY_SIZE(expected); i++) {
		const typeof(*expected) *e = &expected[i];
		int node = fdt_path_offset(fdt, e->path);
		fdt32_t pid[4];

		for (unsigned j = 0; j < e->count; j++)
			pid[j] = cpu_to_fdt32(e->pid[j]);
		if (!uke_front_bytes(fdt, node, "compatible", e->compat, strlen(e->compat) + 1) ||
		    !uke_front_bytes(fdt, node, "cam_hw_pid", pid, e->count * sizeof(*pid)))
			return false;
	}
	return true;
}

static bool camera_engines(const void *fdt)
{
	int soc = fdt_path_offset(fdt, "/soc");
	u32 cc = uke_camss_provider(fdt, "/soc/clock-controller@ade0000",
				    "qcom,sm7675-camcc", "#clock-cells", 1);
	u32 gic = uke_camss_provider(fdt, "/soc/interrupt-controller@17100000",
				     "arm,gic-v3", "#interrupt-cells", 3);

	if (!cc || !gic || !uke_front_u32(fdt, soc, "#address-cells", 1) ||
	    !uke_front_u32(fdt, soc, "#size-cells", 1))
		return false;
	for (unsigned i = 0; i < ARRAY_SIZE(engines); i++) {
		const typeof(*engines) *e = &engines[i];
		int node = fdt_path_offset(fdt, e->path);
		int rail = fdt_path_offset(fdt, e->domain);
		u32 supply = fdt_get_phandle(fdt, rail);
		bool jpeg = e->base == 0xac2a000 || e->base == 0xac2b000;
		fdt32_t regs[6] = { cpu_to_fdt32(e->base), cpu_to_fdt32(e->size),
			cpu_to_fdt32(0xac19000), cpu_to_fdt32(0xac80) };
		fdt32_t irq[] = { cpu_to_fdt32(GIC_SPI), cpu_to_fdt32(e->irq),
				   cpu_to_fdt32(IRQ_TYPE_EDGE_RISING) };
		fdt32_t clocks[14];

		if (e->second_supply) {
			int second = fdt_path_offset(fdt, e->second_domain);
			u32 ph = fdt_get_phandle(fdt, second);

			if (!ph || !uke_front_disabled(fdt, second) ||
			    fdt_node_check_compatible(fdt, second, "qcom,gdsc") ||
			    !uke_front_u32(fdt, node, e->second_supply, ph))
				return false;
		}
		for (unsigned j = 0; j < e->nextra; j++)
			regs[2 + j] = cpu_to_fdt32(e->extra[j]);
		for (unsigned j = 0; j < e->nclocks; j++) {
			clocks[2 * j] = cpu_to_fdt32(cc);
			clocks[2 * j + 1] = cpu_to_fdt32(e->clocks[j]);
		}
		/* The second JPEG tuple describes shared CAMNOC, not another engine. */
		if (!supply || !uke_front_disabled(fdt, rail) ||
		    fdt_node_check_compatible(fdt, rail, "qcom,gdsc") ||
		    !uke_front_u32(fdt, node, e->supply, supply) ||
		    !uke_front_disabled(fdt, node) ||
		    !uke_front_u32(fdt, node, "cell-index", e->index) ||
		    !uke_front_bytes(fdt, node, "reg", regs, jpeg ? 16 : (2 + e->nextra) * 4) ||
		    !uke_camss_mmio_free(fdt, soc, regs, 2 + e->nextra) ||
		    !uke_front_bytes(fdt, node, "clocks", clocks, e->nclocks * 8) ||
		    fdt_getprop(fdt, node, "interrupts-extended", NULL))
			return false;
		if (e->irq) {
			if (uke_camss_inherited_irq(fdt, node) != gic || !BYTES(node, "interrupts", irq))
				return false;
		} else if (fdt_getprop(fdt, node, "interrupts", NULL)) {
			return false;
		}
	}
	return true;
}

/* SFE shares the live IFE context. CRE needs a distinct, idle SID. */
static bool camera_sfe_cre(const void *fdt)
{
	const char *path[] = { SFE0, SFE1, CRE };
	static const u32 rates[][6] = {
		{ 326000000, 466000000, 594000000, 675000000, 785000000, 785000000 },
		{ 133333333, 200000000, 400000000, 480000000, 600000000, 600000000 },
	};
	int ife = fdt_path_offset(fdt, CONTEXT "ife");
	int cre = fdt_path_offset(fdt, CONTEXT "cre");
	int io = fdt_path_offset(fdt, CONTEXT "cre/iova-mem-map/iova-mem-region-io");
	u32 smmu = uke_camss_provider(fdt, "/soc/apps-smmu@15000000",
				     "qcom,sm7675-boot-smmu", "#iommu-cells", 2);
	fdt32_t sid[] = { cpu_to_fdt32(smmu), cpu_to_fdt32(0x18e0), 0 };
	fdt32_t pool[] = { 0, cpu_to_fdt32(0x100000), cpu_to_fdt32(15), cpu_to_fdt32(0xffe00000) };
	fdt32_t length[] = { 0, cpu_to_fdt32(0xffe00000) };

	for (unsigned i = 0; i < ARRAY_SIZE(path); i++) {
		int node = fdt_path_offset(fdt, path[i]);
		fdt32_t clocks[24] = { 0 };

		for (unsigned j = 0; j < 6; j++)
			clocks[4 * j + 1] = cpu_to_fdt32(rates[i == 2][j]);
		if (!BYTES(node, "clock-rates", clocks) ||
		    !BYTES(node, "clock-cntl-level", "lowsvsd1\0lowsvs\0svs\0svs_l1\0nominal\0turbo") ||
		    (i < 2 && !uke_front_u32(fdt, node, "rt-wrapper-base", 0x62000)))
			return false;
	}

	/* CRE's 36-bit pool does not extend its 32-bit IO window. */
	return smmu && uke_camss_smmu(fdt, fdt_node_offset_by_phandle(fdt, smmu), smmu) &&
	       BYTES(ife, "cam-smmu-label", "ife\0sfe") &&
	       uke_front_bytes(fdt, ife, "multiple-client-devices", "", 0) &&
	       uke_front_disabled(fdt, cre) && BYTES(cre, "cam-smmu-label", "cre") &&
	       BYTES(cre, "compatible", "qcom,msm-cam-smmu-cb") &&
	       BYTES(cre, "iommus", sid) && uke_camss_sid_unclaimed(fdt, smmu, 0x18e0, 0) &&
	       uke_front_bytes(fdt, cre, "dma-coherent", "", 0) &&
	       BYTES(cre, "qcom,iommu-dma-addr-pool", pool) &&
	       uke_camss_available(fdt, io) && uke_front_u32(fdt, io, "iova-region-id", 3) &&
	       BYTES(io, "iova-region-name", "io") && BYTES(io, "iova-region-len", length) &&
	       uke_front_bytes(fdt, io, "iova-region-start", pool, 8);
}

static bool camera_isp_memory(const void *fdt)
{
	int node = fdt_path_offset(fdt, ICP);
	int ram = fdt_path_offset(fdt, ICP_RAM);
	u32 ph = fdt_get_phandle(fdt, ram);
	fdt32_t reg[] = { 0, cpu_to_fdt32(0x9b300000), 0, cpu_to_fdt32(0x800000) };
	static const struct { const char *path; u32 start, size; } areas[] = {
		{ ICP_MAP "iova-mem-qdss-region", 0xc0000000, 0x100000 },
		{ ICP_MAP "iova-mem-device-region", 0xc0100000, 0x100000 },
		{ ICP_LOCK, 0xc0100000, 0x1000 },
		{ ICP_MAP "iova-mem-region-fwuncached-region", 0xc0200000, 0x500000 },
		{ ICP_MAP "iova-mem-region-fwuncached-region/iova-mem-region-generic-region",
		  0xc0300000, 0x200000 },
		{ ICP_SYNC, 0xc0200000, 0x100000 },
		{ ICP_MAP "iova-mem-region-shared", 0xc0700000, 0x38e00000 },
	};

	/* The stock ICP manager selects secure PIL. The fitted driver uses
	 * its default PAS ID (33) only when the override is absent.
	 */
	if (!uke_front_bytes(fdt, fdt_path_offset(fdt, "/soc/qcom,cam-icp"),
			     "icp_use_pil", "", 0) ||
	    fdt_getprop(fdt, node, "fw-pas-id", NULL) ||
	    !ph || !uke_camss_available(fdt, ram) || !BYTES(ram, "reg", reg) ||
	    !uke_front_bytes(fdt, ram, "no-map", "", 0) ||
	    fdt_getprop(fdt, ram, "reusable", NULL) ||
	    !uke_front_u32(fdt, node, "memory-region", ph) ||
	    !uke_front_u32(fdt, node, "icp-version", 0x201) ||
	    !BYTES(node, "fw_name", "CAMERA_ICP"))
		return false;
	for (unsigned i = 0; i < ARRAY_SIZE(areas); i++) {
		int id = fdt_path_offset(fdt, areas[i].path);
		fdt32_t start[] = { 0, cpu_to_fdt32(areas[i].start) };
		fdt32_t size[] = { 0, cpu_to_fdt32(areas[i].size) };

		if (!uke_camss_available(fdt, id) || !BYTES(id, "iova-region-start", start) ||
		    !BYTES(id, "iova-region-len", size))
			return false;
	}
	return true;
}

static bool camera_context(const void *fdt, const struct uke_camera_master *m, bool jpeg)
{
	u64 len = m->end - m->start + 1;
	fdt32_t pool[] = { cpu_to_fdt32(m->start >> 32), cpu_to_fdt32(m->start),
			    cpu_to_fdt32(len >> 32), cpu_to_fdt32(len) };
	int cb = fdt_path_offset(fdt, jpeg ? CONTEXT "jpeg" : CONTEXT "icp");
	int map = fdt_subnode_offset(fdt, cb, "iova-mem-map");
	int io = fdt_subnode_offset(fdt, map, "iova-mem-region-io");
	u32 smmu = uke_camss_provider(fdt, "/soc/apps-smmu@15000000",
				       "qcom,sm7675-boot-smmu", "#iommu-cells", 2);
	int n, bytes;
	const fdt32_t *rules, *ids;

	if (!smmu || !m->dma_only || m->mask || m->count != (jpeg ? 1 : 5) ||
	    m->legacy_count != (jpeg ? 4 : 5) ||
	    fdt_path_offset(fdt, m->path) != -FDT_ERR_NOTFOUND ||
	    !uke_front_bytes(fdt, cb, "dma-coherent", "", 0) ||
	    !BYTES(cb, "qcom,iommu-dma-addr-pool", pool) ||
	    !uke_camss_available(fdt, io) || !uke_front_u32(fdt, io, "iova-region-id", 3) ||
	    !BYTES(io, "iova-region-name", "io") ||
	    !uke_front_bytes(fdt, io, "iova-region-start", pool, 8) ||
	    !uke_front_bytes(fdt, io, "iova-region-len", pool + 2, 8))
		return false;
	/* The two original managers still exist. No native handoff yet. */
	for (unsigned i = 0; i < m->legacy_count; i++) {
		int node = fdt_path_offset(fdt, m->legacy[i].path);

		if (fdt_node_check_compatible(fdt, node, m->legacy[i].compatible) ||
		    (i ? !uke_front_disabled(fdt, node) : !BYTES(node, "status", "ok")))
			return false;
	}
	rules = fdt_getprop(fdt, fdt_node_offset_by_phandle(fdt, smmu), "qcom,actlr", &n);
	ids = fdt_getprop(fdt, cb, "iommus", &bytes);
	if (!rules || n <= 0 || n % 12 || !ids || bytes != m->count * 12)
		return false;
	for (unsigned i = 0; i < m->count; i++) {
		unsigned found = 0;

		if (fdt32_to_cpu(ids[i * 3]) != smmu || fdt32_to_cpu(ids[i * 3 + 1]) != m->sid[i] ||
		    ids[i * 3 + 2] || !uke_camss_sid_unclaimed(fdt, smmu, m->sid[i], 0))
			return false;
		for (int j = 0; j < n / 4; j += 3) {
			u32 sid = fdt32_to_cpu(rules[j]), mask = fdt32_to_cpu(rules[j + 1]);

			if ((sid ^ m->sid[i]) & ~mask)
				continue;
			if (mask || fdt32_to_cpu(rules[j + 2]) != m->actlr)
				return false;
			found++;
		}
		if (found != 1)
			return false;
	}
	return true;
}

static bool camera_paths(const void *fdt)
{
	u32 mm = uke_camss_provider(fdt, "/soc/interconnect@1400000",
				    "qcom,cliffs-mmss_noc", "#interconnect-cells", 1);
	u32 mc = uke_camss_provider(fdt, "/soc/interconnect@1",
				    "qcom,cliffs-mc_virt", "#interconnect-cells", 2);
	int jpeg = fdt_path_offset(fdt, "/soc/qcom,cam-jpeg");
	int icp = fdt_path_offset(fdt, "/soc/qcom,cam-icp");
	int cre = fdt_path_offset(fdt, "/soc/qcom,cam-cre");
	int port0 = fdt_path_offset(fdt, CPAS_PORT "0-rd-wr-sum" AXI);
	int port1 = fdt_path_offset(fdt, CPAS_PORT "1-rd-wr-sum" AXI);
	fdt32_t bus[] = { cpu_to_fdt32(mm), cpu_to_fdt32(13), cpu_to_fdt32(mc),
			  cpu_to_fdt32(512), 0 };

	if (!mm || !mc || !uke_front_disabled(fdt, fdt_path_offset(fdt, UKE_CAMSS_CPAS)) ||
	    !BYTES(port0, "interconnects", bus) ||
	    !BYTES(jpeg, "compat-hw-name", "qcom,jpegenc0\0qcom,jpegdma0") ||
	    !BYTES(icp, "compat-hw-name", "qcom,icp\0qcom,ipe0\0qcom,bps") ||
	    !BYTES(cre, "compatible", "qcom,cam-cre") || !BYTES(cre, "status", "ok") ||
	    !BYTES(cre, "compat-hw-name", "qcom,cre") || !uke_front_u32(fdt, cre, "num-cre", 1) ||
	    !BYTES(fdt_path_offset(fdt, CRE), "compatible", "qcom,cre") ||
	    !BYTES(fdt_path_offset(fdt, SFE0), "compatible", "qcom,sfe860") ||
	    !BYTES(fdt_path_offset(fdt, SFE1), "compatible", "qcom,sfe860") ||
	    !uke_front_u32(fdt, jpeg, "num-jpeg-enc", 1) ||
	    !uke_front_u32(fdt, jpeg, "num-jpeg-dma", 1) ||
	    !uke_front_u32(fdt, icp, "num-icp", 1) ||
	    !uke_front_u32(fdt, icp, "num-ipe", 1) ||
	    !uke_front_u32(fdt, icp, "num-bps", 1))
		return false;
	bus[1] = cpu_to_fdt32(12);
	return BYTES(port1, "interconnects", bus);
}

/* Cliffs has two IPCC controllers. Only compute L0 routes IPCLite. */
static const struct { const char *name; u32 pid, client; } ipc_peers[] = {
	{ "apss", 0, 8 }, { "cdsp", 5, 6 }, { "cvp", 6, 10 }, { "cam", 7, 11 },
};

static bool camera_ipc_routes(const void *fdt)
{
	int ipc = fdt_path_offset(fdt, IPCLITE), node;
	u32 ipcc = uke_camss_provider(fdt, "/soc/qcom,ipcc_compute_l0@443000",
				      "qcom,ipcc", "#mbox-cells", 2);
	unsigned count = 0;

	if (!ipcc || ipcc != uke_camss_provider(fdt, "/soc/qcom,ipcc_compute_l0@443000",
						  "qcom,ipcc", "#interrupt-cells", 3) ||
	    !uke_camss_available(fdt, ipc) || !BYTES(ipc, "compatible", "qcom,ipclite") ||
	    !uke_front_u32(fdt, ipc, "major_version", 1) ||
	    !uke_front_u32(fdt, ipc, "minor_version", 0) ||
	    !uke_front_u32(fdt, ipc, "feature_mask_low", 3) ||
	    !uke_front_u32(fdt, ipc, "feature_mask_high", 0))
		return false;
	fdt_for_each_subnode(node, fdt, ipc)
		count++;
	if (count != ARRAY_SIZE(ipc_peers))
		return false;
	for (unsigned i = 0; i < ARRAY_SIZE(ipc_peers); i++) {
		int peer = fdt_subnode_offset(fdt, ipc, ipc_peers[i].name);
		unsigned seen = 0;

		if (!uke_camss_available(fdt, peer) ||
		    !uke_front_u32(fdt, peer, "qcom,remote-pid", ipc_peers[i].pid))
			return false;
		fdt_for_each_subnode(node, fdt, peer) {
			int len;
			const fdt32_t *idx = fdt_getprop(fdt, node, "index", &len);
			u32 signal, client;

			if (!idx || len != sizeof(*idx) || !uke_camss_available(fdt, node))
				return false;
			signal = fdt32_to_cpu(*idx);
			if (signal >= 6 || (seen & (1u << signal)))
				return false;
			seen |= 1u << signal;
			/* APSS memory initialization is broadcast, unlike its data FIFO. */
			client = !ipc_peers[i].pid && signal == 1 ? 0xf000 : ipc_peers[i].client;
			fdt32_t tx[] = { cpu_to_fdt32(ipcc), cpu_to_fdt32(client),
					 cpu_to_fdt32(signal) };
			fdt32_t rx[] = { tx[1], tx[2], cpu_to_fdt32(IRQ_TYPE_EDGE_RISING) };

			if (!BYTES(node, "mboxes", tx) || !BYTES(node, "interrupts", rx) ||
			    !uke_front_u32(fdt, node, "interrupt-parent", ipcc) ||
			    fdt_getprop(fdt, node, "interrupts-extended", NULL))
				return false;
		}
		if (seen != 0x3f)
			return false;
	}
	return true;
}

/* The same physical memory has distinct IOVAs in ICP and EVA. The mutex
 * window also differs in size. Do not treat either region as a DMA pool.
 */
static bool camera_sync_memory(const void *fdt)
{
	int ipc = fdt_path_offset(fdt, IPCLITE), eva = fdt_path_offset(fdt, EVA);
	int cvp = fdt_path_offset(fdt, EVA_RAM);
	u32 cvp_ph = fdt_get_phandle(fdt, cvp);
	fdt32_t cvp_reg[] = { 0, cpu_to_fdt32(0x9919c000), 0, cpu_to_fdt32(0x700000) };
	int ram = fdt_path_offset(fdt, SYNC_RAM), sync = fdt_path_offset(fdt, ICP_SYNC);
	int lock = fdt_path_offset(fdt, ICP_LOCK), mgr = fdt_path_offset(fdt, "/soc/qcom,cam-icp");
	u32 hw = uke_camss_provider(fdt, "/soc/hwlock", "qcom,tcsr-mutex", "#hwlock-cells", 1);
	u32 ph = fdt_get_phandle(fdt, ram);
	fdt32_t hwlocks[] = { cpu_to_fdt32(hw), cpu_to_fdt32(11) };
	fdt32_t shared[] = { 0, cpu_to_fdt32(0x82600000), 0, cpu_to_fdt32(0x100000) };
	fdt32_t mapping[] = { cpu_to_fdt32(0xfe500000), shared[3], shared[1] };
	fdt32_t mutex[] = { cpu_to_fdt32(0xffb00000), cpu_to_fdt32(0x2000),
			     cpu_to_fdt32(0x01f4a000) };

	return hw && ph && uke_camss_available(fdt, ram) && BYTES(ram, "reg", shared) &&
		uke_front_bytes(fdt, ram, "no-map", "", 0) && !fdt_getprop(fdt, ram, "reusable", NULL) &&
		uke_front_u32(fdt, ipc, "memory-region", ph) && BYTES(ipc, "hwlocks", hwlocks) &&
		uke_camss_available(fdt, eva) && BYTES(eva, "compatible", "qcom,sm7675-eva") &&
		cvp_ph && uke_camss_available(fdt, cvp) && BYTES(cvp, "reg", cvp_reg) &&
		uke_front_bytes(fdt, cvp, "no-map", "", 0) && !fdt_getprop(fdt, cvp, "reusable", NULL) &&
		uke_front_u32(fdt, eva, "memory-region", cvp_ph) && uke_front_u32(fdt, eva, "pas-id", 26) &&
		BYTES(eva, "firmware-name", "evass-lt.mbn") &&
		BYTES(eva, "ipclite_mappings", mapping) && BYTES(eva, "hwmutex_mappings", mutex) &&
		uke_front_bytes(fdt, mgr, "synx_signaling_en", "", 0) &&
		uke_front_u32(fdt, sync, "phy-addr", fdt32_to_cpu(shared[1])) &&
		BYTES(sync, "iova-region-name", "global_sync") &&
		uke_front_u32(fdt, lock, "phy-addr", fdt32_to_cpu(mutex[2])) &&
		BYTES(lock, "iova-region-name", "synx_hwmutex");
}

static const char *camera_check(const void *fdt)
{
	bool jpeg = false, icp = false;

	if (!camera_sfe_cre(fdt))
		return "SFE or CRE clock and SMMU resources";
	if (!camera_engine_ids(fdt))
		return "camera engine revision or port";
	if (!camera_engines(fdt))
		return "camera engine resources";
	if (!camera_ipc_routes(fdt))
		return "IPCLite routes";
	if (!camera_sync_memory(fdt))
		return "ICP and EVA synchronization memory";
	if (!camera_isp_memory(fdt))
		return "ICP firmware or IO reservations";
	if (!camera_paths(fdt))
		return "camera CPAS or managers";
	for (unsigned i = 0; i < ARRAY_SIZE(uke_camera_masters); i++) {
		const struct uke_camera_master *m = &uke_camera_masters[i];

		if (!strcmp(m->compatible, "qcom,sm7675-camss-jpeg")) {
			if (jpeg || !camera_context(fdt, m, true))
				return "JPEG context";
			jpeg = true;
		}
		if (!strcmp(m->compatible, "qcom,sm7675-camss-icp")) {
			if (icp || !camera_context(fdt, m, false))
				return "ICP context";
			icp = true;
		}
	}
	return jpeg && icp ? NULL : "missing camera profile";
}

/* Change one property at a time on a new scratch copy, never on the input. */
static void check_camera_resources(const void *fdt)
{
	static const struct { const char *path, *key; } changes[] = {
		{ JPEG, "interrupts" }, { JDMA, "interrupts" }, { ICP, "interrupts" },
		{ JPEG, "gdsc-supply" }, { BPS, "bps-vdd-supply" }, { IPE, "ipe0-vdd-supply" },
		{ ICP, "memory-region" }, { ICP_RAM, "reg" }, { ICP_RAM, "no-map" },
		{ ICP, "fw_name" }, { ICP, "icp-version" },
		{ ICP_MAP "iova-mem-region-shared", "iova-region-len" },
		{ ICP_MAP "iova-mem-region-fwuncached-region", "iova-region-start" },
		{ ICP_MAP "iova-mem-region-io", "iova-region-len" },
		{ CONTEXT "jpeg", "qcom,iommu-dma-addr-pool" },
		{ CONTEXT "icp", "qcom,iommu-dma-addr-pool" },
		{ CONTEXT "jpeg", "iommus" }, { CONTEXT "icp", "iommus" },
		{ CONTEXT "jpeg", "dma-coherent" }, { CONTEXT "icp", "status" },
		{ "/soc/qcom,cam-jpeg", "compat-hw-name" }, { "/soc/qcom,cam-icp", "num-bps" },
		{ CPAS_PORT "0-rd-wr-sum" AXI, "interconnects" },
		{ CPAS_PORT "1-rd-wr-sum" AXI, "interconnects" },
		{ SFE0, "sfe0-supply" }, { SFE1, "sfe1-supply" }, { SFE1, "cell-index" },
		{ SFE0, "clock-rates" }, { SFE1, "clock-rates" }, { CRE, "clock-rates" },
		{ SFE0, "rt-wrapper-base" }, { SFE1, "rt-wrapper-base" }, { CRE, "clock-cntl-level" },
		{ CONTEXT "ife", "cam-smmu-label" }, { CONTEXT "ife", "multiple-client-devices" },
		{ CONTEXT "cre", "iommus" }, { CONTEXT "cre", "cam-smmu-label" },
		{ CONTEXT "cre", "dma-coherent" }, { CONTEXT "cre", "qcom,iommu-dma-addr-pool" },
		{ CONTEXT "cre/iova-mem-map/iova-mem-region-io", "iova-region-len" },
		{ CONTEXT "cre/iova-mem-map/iova-mem-region-io", "iova-region-start" },
		{ SFE0, "interrupts" }, { SFE1, "interrupts" }, { CRE, "interrupts" },
		{ CRE, "reg" }, { CRE, "gdsc-supply" }, { "/soc/qcom,cam-cre", "num-cre" },
		{ "/soc/qcom,cam-icp", "synx_signaling_en" },
		{ "/soc/qcom,cam-icp", "icp_use_pil" }, { EVA, "pas-id" },
		{ EVA_RAM, "reg" }, { EVA_RAM, "no-map" }, { EVA, "memory-region" },
		{ ICP_SYNC, "phy-addr" }, { ICP_SYNC, "iova-region-start" },
		{ ICP_LOCK, "phy-addr" }, { ICP_LOCK, "iova-region-len" },
		{ IPCLITE, "hwlocks" }, { IPCLITE, "memory-region" },
		{ IPCLITE, "feature_mask_low" }, { IPCLITE, "major_version" },
		{ SYNC_RAM, "reg" }, { SYNC_RAM, "no-map" },
		{ EVA, "ipclite_mappings" }, { EVA, "hwmutex_mappings" }, { EVA, "firmware-name" },
	};
	const char *error = camera_check(fdt);
	unsigned tests = 0;

	require(!error, error);
	for (unsigned i = 0; i < ARRAY_SIZE(changes); i++) {
		int bytes;
		const char *key = changes[i].key;
		memcpy(input, fdt, fdt_totalsize(fdt));
		int node = fdt_path_offset(input, changes[i].path);
		unsigned char *v = fdt_getprop_w(input, node, key, &bytes);

		require(v != NULL, key);
		if (bytes)
			v[bytes - 1] ^= 1;
		else
			require(!fdt_delprop(input, node, key), key);
		require(camera_check(input) != NULL, key);
		tests++;
	}
	for (unsigned i = 0; i < ARRAY_SIZE(ipc_peers); i++) {
		int parent = fdt_path_offset(fdt, IPCLITE);
		int peer = fdt_subnode_offset(fdt, parent, ipc_peers[i].name), node;

		fdt_for_each_subnode(node, fdt, peer) {
			const char *keys[] = { "interrupt-parent", "index", "mboxes", "interrupts" };

			for (unsigned j = 0; j < ARRAY_SIZE(keys); j++) {
				memcpy(input, fdt, fdt_totalsize(fdt));
				fdt32_t *p = fdt_getprop_w(input, node, keys[j], NULL);

				require(p != NULL, keys[j]);
				/* Corrupt the client in TX and RX, including the broadcast slot. */
				unsigned cell = !strcmp(keys[j], "mboxes") ? 1 : 0;
				p[cell] ^= cpu_to_fdt32(1);
				require(!camera_ipc_routes(input), keys[j]);
				tests++;
			}
		}
	}
	for (unsigned i = 0; i < ARRAY_SIZE(engines); i++) {
		const typeof(*engines) *e = &engines[i];

		for (unsigned j = 0; j < e->nclocks; j++) {
			memcpy(input, fdt, fdt_totalsize(fdt));
			int node = fdt_path_offset(input, e->path);
			fdt32_t *v = fdt_getprop_w(input, node, "clocks", NULL);

			v[2 * j + 1] ^= cpu_to_fdt32(1);
			require(!camera_engines(input), "wrong camera clock");
			tests++;
		}
		for (unsigned j = 0; j <= e->nextra; j += 2) {
			u32 start = j ? e->extra[j - 2] : e->base;
			u32 len = j ? e->extra[j - 1] : e->size;
			fdt32_t alias[] = { cpu_to_fdt32(start + len - 1), cpu_to_fdt32(2) };
		const char *keys[] = { "compatible", "cam_hw_pid" };

		for (unsigned j = 0; j < ARRAY_SIZE(keys); j++) {
			memcpy(input, fdt, fdt_totalsize(fdt));
			int node = fdt_path_offset(input, e->path);

			require(!fdt_delprop(input, node, keys[j]), keys[j]);
			require(!camera_engine_ids(input), "missing camera identity");
			tests++;
		}
		for (unsigned j = 0; ; j++) {
			int bytes;

			memcpy(input, fdt, fdt_totalsize(fdt));
			int node = fdt_path_offset(input, e->path);
			fdt32_t *pid = fdt_getprop_w(input, node, "cam_hw_pid", &bytes);

			require(pid && bytes > 0 && bytes % 4 == 0, "camera PID list");
			if (j >= (unsigned)bytes / 4)
				break;
			pid[j] ^= cpu_to_fdt32(1);
			require(!camera_engine_ids(input), "wrong camera PID");
			tests++;
		}

			require(!fdt_open_into(fdt, input, sizeof(input)), "copy for MMIO test");
			int node = fdt_add_subnode(input, fdt_path_offset(input, "/soc"), "test-owner");
			require(node >= 0 && !fdt_setprop(input, node, "reg", alias, sizeof(alias)),
				"camera MMIO alias");
			require(!camera_engines(input), "overlapping camera MMIO");
			tests++;
		}
	}
	u32 smmu = uke_front_phandle(fdt, "/soc/apps-smmu@15000000");
	for (unsigned i = 0; i < ARRAY_SIZE(uke_camera_masters); i++) {
		const struct uke_camera_master *m = &uke_camera_masters[i];

		if (!m->legacy_count)
			continue;
		for (unsigned j = 0; j < m->count; j++) {
			fdt32_t stream[] = { cpu_to_fdt32(smmu), cpu_to_fdt32(m->sid[j]), 0 };
			fdt32_t broad[] = { cpu_to_fdt32(m->sid[j] & ~0x20),
					    cpu_to_fdt32(0x20), cpu_to_fdt32(m->actlr) };
			require(!fdt_open_into(fdt, input, sizeof(input)), "copy for SID test");
			int node = fdt_add_subnode(input, fdt_path_offset(input, "/soc"), "test-owner");
			require(node >= 0 && !fdt_setprop(input, node, "iommus", stream, sizeof(stream)),
				"camera SID alias");
			require(camera_check(input) != NULL, "claimed camera SID");
			require(!fdt_open_into(fdt, input, sizeof(input)), "copy for ACTLR test");
			node = fdt_node_offset_by_phandle(input, smmu);
			require(!fdt_appendprop(input, node, "qcom,actlr", broad, sizeof(broad)),
				"insert ambiguous ACTLR rule");
			require(camera_check(input) != NULL, "overlapping camera rule");
			tests += 2;
		}
	}
	fprintf(stderr, "Camera resources: %zu disabled engines, 2 contexts, "
		"24 IPCLite routes, %u rejections\n", ARRAY_SIZE(engines), tests);
}
#undef BYTES
