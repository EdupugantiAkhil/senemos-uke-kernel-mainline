// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the lifetime of a published DMA mapping through hardware shutdown.
 * The final read is injected, not evidence of the timing of a real fault.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
#define __iomem
#define BIT(n) (1U << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define fallthrough __attribute__((fallthrough))
#include "regs.inc"
struct device { int core; };
struct dev_pm_domain_list { struct device *pd_devs[2]; };
struct icc_path { int id; };
struct reset_control { int assert_id, release_id; };
struct clk_bulk_data { void *clk; };
struct uke_eva_dma { bool firmware_visible; };
#include "pas.inc"
#include "power.inc"
struct uke_eva_vpu5 {
	u8 *regs;
	struct device *hw_core;
	int watchdog;
	struct reset_control *xo;
	struct uke_eva_pas *pas;
	struct uke_eva_dma *queues;
	bool irqs_armed, unmasked;
};
struct sm7675_eva_native {
	struct uke_eva_power power;
	struct uke_eva_dma dma;
	struct uke_eva_pas pas;
	struct uke_eva_vpu5 link;
	bool link_initialized;
};
enum step { OK, SUSPEND, DISARM, QUIESCE, PAS_STOP, XO, IDLE, PREPARE, BUS, ENGINE,
	    UNBUS, UNENGINE, AON, MASK, UNMASK, UNMAP, MEMORY, CFG, CORE_PUT, ENGINE_PUT };
static struct sm7675_eva_native e;
static struct device core = { 1 }, engine;
static struct dev_pm_domain_list domains = { { &engine, &core } };
static struct reset_control bus = {BUS, UNBUS}, reset_engine = {ENGINE, UNENGINE}, xo = {MASK, UNMASK};
static struct icc_path config = {CFG}, memory = {MEMORY};
static u8 mmio[1 << 20];
static unsigned int releases, metadata, settled, domain_puts, checked, reads;
static int failure;
static bool leased, published, core_off, busy_noc, hw_control;
#ifdef EVA_CORE_LPI_CONTROL
static bool domain_hw, no_collapse, refuse_handoff, refuse_takeback, lpi_timeout, smmu;
static unsigned int bridges, accepts;
#define atomic_read(v) (*(v))
#define qcom_uke_eva_faulted() smmu

static bool dev_pm_genpd_get_hwmode(struct device *dev)
{
	assert(dev == &core);
	return domain_hw;
}

static int dev_pm_genpd_set_hwmode(struct device *dev, bool hw)
{
	assert(leased && dev == &core && domain_hw != hw && !releases);
	if (hw && refuse_handoff)
		return -EOPNOTSUPP;
	hw_control = hw;
	if (!hw && refuse_takeback)
		return -ETIMEDOUT;
	domain_hw = hw;
	core_off = hw && !no_collapse;
	return 0;
}

static void write_mock(u32 value, u8 *addr)
{
	assert(leased && !releases);
	if (addr == mmio + EVA_CORE_LPI_CONTROL) {
		assert(!core_off && domain_hw && hw_control && value == !*addr);
		if (!value && !lpi_timeout)
			accepts++;
	}
	if (addr == mmio + EVA_CORE_BRIDGE_RESET) {
		const u32 order[] = { 3, 2, 0 };
		assert(!core_off && hw_control && accepts && !mmio[EVA_CORE_LPI_CONTROL]);
		assert(bridges < ARRAY_SIZE(order) && value == order[bridges]);
		bridges++;
	}
	*addr = value;
}
#endif

static int inject(int event)
{
	if (event != failure)
		return 0;
	failure = OK;
	return -EIO;
}

static void late_read(void)
{
	if (published) {
		assert(e.dma.firmware_visible && !releases && !metadata);
		reads++;
	}
}

static int uke_eva_dma_release(struct uke_eva_dma *q, bool quiesced)
{
	if (!q->firmware_visible)
		return 0;
	assert(quiesced && e.pas.phase == UKE_EVA_PAS_STOPPED);
	if (inject(UNMAP))
		return -EIO;
	q->firmware_visible = false;
	releases++;
	return 0;
}

#define qcom_pas_metadata_release(ctx) ((void)metadata++)
#define uke_eva_pas_suspend(pas) inject(SUSPEND)
#define uke_eva_vpu5_quiesce_cpu(link) inject(QUIESCE)
#define mutex_lock(lock) ((void)0)
#define mutex_unlock(lock) ((void)0)

static int uke_eva_vpu5_disarm_irqs(struct uke_eva_vpu5 *l)
{
	if (inject(DISARM))
		return -EIO;
	l->irqs_armed = l->unmasked = false;
	return 0;
}

static int secure_stop(void)
{
	assert(!e.link.irqs_armed && !e.link.unmasked);
	return inject(PAS_STOP);
}
#define qcom_pas_shutdown(id) secure_stop()
#define eva_pas_release_image(pas) ((void)0)

static int reset_control_acquire(struct reset_control *r)
{
	assert(r == &xo && !leased);
	if (inject(XO))
		return -EIO;
	leased = true;
	return 0;
}

static void reset_control_release(struct reset_control *r)
{
	assert(r == &xo && leased);
	leased = false;
}

static int reset_control_assert(struct reset_control *r)
{
	assert(leased);
	late_read();
	return inject(r->assert_id);
}

static int reset_control_deassert(struct reset_control *r)
{
	assert(leased);
	late_read();
	return inject(r->release_id);
}

static int pm_runtime_put_sync_suspend(struct device *d)
{
	if (d == &core) {
		assert(!e.link.hw_core && !hw_control);
		late_read();
		core_off = true;
		return inject(CORE_PUT);
	}
	assert(!e.dma.firmware_visible && settled && !leased);
	domain_puts++;
	return inject(ENGINE_PUT);
}

static int uke_eva_vpu5_prepare_engine_stop(struct uke_eva_vpu5 *l)
{
	assert(leased);
	late_read();
	return inject(PREPARE);
}

static u32 readl(const u8 *addr)
{
	assert(leased);
	switch (addr - mmio) {
	case EVA_CC_CORE_GDSC:
		return (core_off ? 0 : EVA_CC_GDSC_ON) | (hw_control ? EVA_CC_GDSC_HW_CTRL : 0);
#ifdef EVA_CORE_LPI_CONTROL
	case EVA_CORE_LPI_STATUS:
		assert(mmio[EVA_CORE_LPI_CONTROL] && !core_off);
		return lpi_timeout ? 0 : EVA_CORE_LPI_ACCEPT;
#endif
	case EVA_SS_IDLE_STATUS:
		assert(!core_off);
		checked++;
		return inject(IDLE) ? 0 : EVA_SS_DMA_IDLE;
	case EVA_NOC_RESET_ACK: return busy_noc;
	case EVA_CC_CORE_CBCR:
	case EVA_WRAPPER_CORE_CONFIG:
		assert(!core_off);
		return 0;
	default: return *addr;
	}
}

static void usleep_range(unsigned min, unsigned max)
{
	if (min == 400) {
		late_read();
		assert(max == 500 && leased);
		settled++;
	}
}

#define eva_vpu5_engine_running(base) true
#ifdef EVA_CORE_LPI_CONTROL
#define writel(v, p) write_mock(v, p)
#else
#define writel(v, p) (*(p) = (v))
#endif
#define readl_poll_timeout(a, v, cond, lo, hi) ((v) = readl(a), \
	(((u8 *)(a) == mmio + EVA_AON_WRAPPER_SPARE && inject(AON)) || !(cond)) ? -ETIMEDOUT : 0)
#define clk_bulk_disable_unprepare(n, c) ((void)0)
#define clk_disable_unprepare(c) ((void)0)
#define icc_set_bw(path, avg, peak) inject((path)->id)
#include "stop.inc"

static void init(int fault, bool sent)
{
	failure = fault;
	published = sent;
	leased = core_off = busy_noc = hw_control = false;
#ifdef EVA_CORE_LPI_CONTROL
	domain_hw = no_collapse = refuse_handoff = refuse_takeback = lpi_timeout = smmu = false;
	bridges = accepts = 0;
#endif
	releases = metadata = settled = domain_puts = checked = reads = 0;
	memset(mmio, 0, sizeof(mmio));
	e = (struct sm7675_eva_native) {
		.power = { .powered = true, .domains = &domains, .bus_reset = &bus,
			   .engine_reset = &reset_engine, .xo = &xo, .config_path = &config,
			   .memory_path = &memory, .owned = EVA_CFG_VOTE | EVA_MEMORY_VOTE |
			   EVA_ENGINE_DOMAIN | EVA_IFACE_CLOCK | EVA_ENGINE_CLOCK |
			   EVA_CORE_DOMAIN | EVA_EXECUTION_CLOCKS },
		.pas = { .phase = sent ? UKE_EVA_PAS_AUTHENTICATED : UKE_EVA_PAS_READY,
			 .queues = sent ? &e.dma : NULL },
		.dma.firmware_visible = sent,
		.link = { .regs = mmio, .xo = &xo, .pas = &e.pas, .queues = &e.dma,
			  .irqs_armed = true, .unmasked = true },
		.link_initialized = true,
	};
}

#ifdef EVA_CORE_LPI_CONTROL
static void test_handoff(void)
{
	for (int i = 0; i < 2; i++) {
		init(OK, true);
		assert(!eva_vpu5_handoff_core(&e.link, &core));
		assert(!leased && domain_hw && core_off);
		assert(eva_vpu5_handoff_core(&e.link, &core) == -EBUSY);
		core_off = !i;
		assert(!sm7675_eva_stop(&e));
		assert(!e.link.hw_core && !domain_hw && !leased && !hw_control);
		assert(bridges == i * 3 && accepts == i && releases == 1 && checked == 1 + i);
	}
	init(OK, true);
	refuse_handoff = true;
	assert(eva_vpu5_handoff_core(&e.link, &core) == -EOPNOTSUPP && !leased);
	assert(!e.link.hw_core && !sm7675_eva_stop(&e));
	init(XO, true);
	assert(eva_vpu5_handoff_core(&e.link, &core) == -EIO && !leased && !domain_hw);
	smmu = true;
	assert(eva_vpu5_handoff_core(&e.link, &core) == -EIO && !domain_hw);
	smmu = false;
	no_collapse = true;
	assert(eva_vpu5_handoff_core(&e.link, &core) == -ETIMEDOUT);
	assert(!leased && e.link.hw_core && domain_hw && !core_off);
	lpi_timeout = true;
	assert(sm7675_eva_stop(&e) == -ETIMEDOUT);
	assert(!mmio[EVA_CORE_LPI_CONTROL] && !bridges && !leased && !releases && domain_hw);
	lpi_timeout = false;
	refuse_takeback = true;
	assert(sm7675_eva_stop(&e) == -ETIMEDOUT);
	assert(!leased && !releases && !hw_control && domain_hw && bridges == 3);
	refuse_takeback = false;
	assert(!sm7675_eva_stop(&e) && !domain_hw && bridges == 3 && releases == 1);
	init(OK, true);
	assert(!eva_vpu5_handoff_core(&e.link, &core));
	busy_noc = true;
	assert(sm7675_eva_stop(&e) == -EBUSY && !releases && !checked && core_off);
	busy_noc = false;
	assert(!sm7675_eva_stop(&e) && !e.link.hw_core);
	puts("EVA genpd handoff, collapsed and powered stop, NoC and takeback failures passed");
}
#endif

int main(void)
{
#ifdef EVA_CORE_LPI_CONTROL
	test_handoff();
#endif
	for (int i = OK; i <= ENGINE_PUT; i++) {
		init(i, true);
		int ret = sm7675_eva_stop(&e);
		assert((i == OK) == !ret);
		if (ret) {
			assert(e.link_initialized && e.power.powered);
			if (i <= UNMAP || i == CORE_PUT)
				assert(!releases && !metadata && e.dma.firmware_visible);
			if (i == PAS_STOP || i == CORE_PUT || i == ENGINE_PUT) {
				assert(sm7675_eva_stop(&e) && e.power.owned != 0);
				continue;
			}
			assert(!sm7675_eva_stop(&e));
		}
		assert(!e.power.owned && !e.link_initialized && !e.power.powered && !leased);
		assert(releases == 1 && metadata == 1 && settled == 1 && domain_puts == 1);
		assert(reads >= 9 && checked == (i == IDLE ? 2 : 1));
	}
	for (int collapsed = 0; collapsed <= 1; collapsed++) {
		init(OK, true);
		core_off = collapsed;
		busy_noc = true;
		assert(sm7675_eva_stop(&e) == -EBUSY);
		assert(!releases && !settled && e.dma.firmware_visible && !leased);
		busy_noc = false;
		assert(!sm7675_eva_stop(&e));
		assert(releases == 1 && metadata == 1 && settled == 1);
		assert(checked == (collapsed ? 0 : 2));
	}
	init(OK, true);
	hw_control = true;
	assert(sm7675_eva_stop(&e) == -EBUSY);
	assert(!releases && !settled && !checked);
	hw_control = false;
	assert(!sm7675_eva_stop(&e) && releases == 1);
	init(OK, true);
	e.pas.queues = NULL;
	assert(sm7675_eva_stop(&e) == -EBUSY);
	assert(!releases && !metadata && !settled);
	init(OK, true);
	e.pas.phase = UKE_EVA_PAS_ATTEMPTED;
	assert(!sm7675_eva_stop(&e) && metadata == 1 && releases == 1);
	init(OK, false);
	assert(!sm7675_eva_stop(&e));
	assert(!releases && !metadata && !reads && !checked && !e.power.owned);
	printf("EVA shutdown: delayed DMA, ordered reset, retries and retained ownership passed\n");
}
