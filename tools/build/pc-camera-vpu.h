/* SPDX-License-Identifier: GPL-2.0-only */
/* Replay issue and completion with an in-memory transport and no MMIO. */
typedef uint8_t u8;
struct uke_eva_vpu5_expected_reply { int kind; };
struct uke_eva_vpu5 {
	u8 *regs;
	bool issued, doorbell_sent;
	struct uke_eva_vpu5_expected_reply expected;
	int result, watchdog;
};
static unsigned leases, locks_held, enqueues;
#define EVA_HFI_REPLY_PENDING (-EINPROGRESS)
#define reset_control_acquire(x) (leases++, 0)
#define reset_control_release(x) do { assert(leases == 1); leases--; } while (0)
#define spin_lock_irqsave(lock, flags) do { (flags) = 0; locks_held++; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { assert(!(flags) && locks_held == 1); locks_held--; } while (0)
#define reinit_completion(reply) ((void)0)
#define atomic_set(p, v) (*(p) = (v))
#define uke_eva_hfi_enqueue(q, s, p, n, notify) (enqueues++, *(notify) = false, 0)
#define eva_vpu5_finish_locked(link, ret) ((link)->result = (ret))
#define eva_vpu5_finish(link, ret) ((link)->result = (ret))
#define wait_for_completion_timeout(reply, ms) 1
#define EVA_HFI_DOORBELL 0
#define EVA_HFI_IRQ_MASK 0
#undef readl
#define readl(p) ((void)(p))
#define writel(v, p) assert(0)
#include "eva-transfer.h"
#undef writel
#undef readl
#define readl(p) (*(const u32 *)(p))
#undef uke_eva_hfi_enqueue

static void exercise_fault_transfer(void)
{
	struct uke_eva_vpu5 link = { 0 };
	const struct uke_eva_vpu5_expected_reply reply = { 0 };
	const u8 packet[4] = { 0 };

	assert(!eva_vpu5_issue(&link, packet, sizeof(packet), &reply));
	assert(link.issued && enqueues == 1 && !locks_held && !leases);
	link.result = 0;
	assert(!eva_vpu5_wait(&link));
	dma_error = true;
	assert(eva_vpu5_wait(&link) == -EIO);
	assert(eva_vpu5_issue(&link, packet, sizeof(packet), &reply) == -EIO);
	assert(enqueues == 1 && !locks_held && !leases);
	dma_error = false; /* Fresh fixture for the ownership test. */
}
