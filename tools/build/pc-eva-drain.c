// SPDX-License-Identifier: GPL-2.0-only
/* The mock provides packet transport only. Use the real session state
 * transitions, HFI packet encoders, reply validation and readiness checks.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include "uke-eva-hfi.h"
#define BIT(x) (1U << (x))
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint64_t dma_addr_t;
#include "types.inc"

struct uke_eva_dma {
	bool firmware_visible;
	dma_addr_t arp_iova;
	u8 *host;
};
struct uke_eva_vpu5 {
	struct uke_eva_dma *queues;
	bool irqs_armed, unmasked, issued;
	struct uke_eva_vpu5_expected_reply expected;
	u8 message[UKE_EVA_MSG_MAX_BYTES];
	int result, watchdog;
	u32 session_cookie;
	enum uke_eva_dme_state dme_state;
	u8 *regs;
};
static struct uke_eva_dma dma;
static struct uke_eva_vpu5 link;
static u8 registers[1 << 20];
static u8 host[UKE_EVA_HOST_BYTES];
static u8 *header = host + UKE_EVA_TABLE_HEADER_BYTES + UKE_EVA_QUEUE_HEADER_BYTES;
static bool stale_first, fatal_after, dropped;
static u32 sent[12], fail, ack, cookie, reply_bytes, error;
static int count, waits, samples;
#ifdef UKE_EVA_PROPERTY_POWER_PLANE
static unsigned int power_commands;
static bool refuse_power;
#endif
static bool locked, leased, fault, no_wfi, refuse_xo, not_ready, late_fault;
static u32 status;
#define mutex_lock(x) do { assert(!locked); locked = true; } while (0)
#define mutex_unlock(x) do { assert(locked && !leased); locked = false; } while (0)
#define atomic_read(x) (*(x))
#define dev_err(...) ((void)0)
#define dev_err_ratelimited(...) ((void)0)
#define __iomem
#define dma_mb() ((void)0)
#define dma_rmb() ((void)0)
#define writel(v, a) do { (void)(a); assert(0); } while (0)
#define eva_vpu5_fault(l, r) ((l)->result = (r))
#define eva_vpu5_finish(l, r) ((l)->result = (r))
#define uke_eva_dma_prepare_arp(q) 0
#define qcom_uke_eva_faulted() fault
#define reset_control_acquire(x) (assert(locked && !leased), refuse_xo ? -EBUSY : (leased = true, 0))
#define reset_control_release(x) do { assert(leased); leased = false; } while (0)
#define readl(p) sample(p)
#define read_poll_timeout(op, v, ready, delay, timeout, first, ...) ({ \
	int left = 4; \
	do { (v) = op(__VA_ARGS__); } while (!(ready) && --left); \
	left ? 0 : -ETIMEDOUT; \
})

static __attribute__((unused)) u32 sample(u8 *addr)
{
	assert(leased && locked);
	if (addr == registers + 0xc0010)
		return !no_wfi;
	assert(addr == registers + 0xa004c);
	samples++;
	return status;
}

#include "receive.inc"

/* Simulate firmware publication across the end of the message ring. */
static void publish(u32 type, u32 session, u32 code, u32 bytes)
{
	u8 *ring = host + UKE_EVA_TABLE_BYTES + UKE_EVA_QUEUE_BYTES;
	u32 pos = uke_eva_hfi_get(header + UKE_EVA_WRITE_INDEX_OFFSET) * 4;
	u8 reply[48] = { };

	assert(bytes <= sizeof(reply) && bytes >= 16 && !(bytes % 4));
	uke_eva_hfi_put(reply, bytes);
	uke_eva_hfi_put(reply + 4, type);
	uke_eva_hfi_put(reply + 8, session);
	uke_eva_hfi_put(reply + 12, code);
	for (u32 i = 0; i < bytes; i++)
		ring[(pos + i) % UKE_EVA_QUEUE_BYTES] = reply[i];
	uke_eva_hfi_put(header + UKE_EVA_WRITE_INDEX_OFFSET,
			((pos + bytes) % UKE_EVA_QUEUE_BYTES) / 4);
}

static int eva_vpu5_issue(struct uke_eva_vpu5 *l, const u8 *packet, size_t bytes,
			  const struct uke_eva_vpu5_expected_reply *expected)
{
	u32 cmd = uke_eva_hfi_get(packet + 4);
	assert(locked && !leased && count < 12 && bytes == uke_eva_hfi_get(packet));
	if (fault)
		return -EIO;
#ifdef UKE_EVA_PROPERTY_POWER_PLANE
	if (cmd == 0x10005 && uke_eva_hfi_get(packet + 12) == 5) {
		assert(!expected && count == 1 && sent[0] == 0x10005);
		assert(!power_commands++ && bytes == 24);
		assert(uke_eva_hfi_get(packet + 8) == 1 && uke_eva_hfi_get(packet + 16) == 1);
		assert(!uke_eva_hfi_get(packet + 20));
		return refuse_power ? -EIO : 0;
	}
	if (cmd == 0x10007)
		assert(power_commands == 1);
#endif
	sent[count++] = cmd;
	if (cmd == 0x10005) {
		assert(!expected && bytes == 20 && uke_eva_hfi_get(packet + 8) == 1);
		assert(uke_eva_hfi_get(packet + 12) == 4 && uke_eva_hfi_get(packet + 16) == 1);
	} else if (cmd == 0x10002) {
		assert(!expected && bytes == 8 && (status & BIT(30)) && !no_wfi);
		fault = late_fault;
		if (!not_ready)
			status = BIT(8);
	} else {
		const struct uke_eva_hfi_session_operation *op;

		assert(expected && expected->session == 42 && uke_eva_hfi_get(packet + 8) == 42);
		op = &uke_eva_hfi_sessions[expected->step];
		assert(op->command == cmd && op->command_bytes == bytes);
		l->issued = true;
		l->expected = *expected;
		l->result = EVA_HFI_REPLY_PENDING;
		if (cmd == 0x04011061) {
			u32 tail = UKE_EVA_QUEUE_BYTES / 4 - 2;

			assert(bytes == 12);
			uke_eva_hfi_put(header + UKE_EVA_WRITE_INDEX_OFFSET, tail);
			uke_eva_hfi_put(header + UKE_EVA_READ_INDEX_OFFSET, tail);
			if (stale_first)
				publish(ack, 99, 0, 44);
			if (!dropped)
				publish(ack, cookie, error, reply_bytes);
			if (fatal_after)
				publish(UKE_EVA_MSG_EVENT_NOTIFY, 42, UKE_EVA_EVENT_SYS_ERROR, 28);
		} else {
			publish(op->reply, 42, 0, op->minimum_reply_bytes);
		}
	}
	return cmd == fail ? -EIO : 0;
}

static int eva_vpu5_wait(struct uke_eva_vpu5 *l)
{
	assert(!locked && !leased);
	waits++;
	eva_vpu5_drain_reply(l);
	if (!l->result)
		assert(uke_eva_hfi_get(header + UKE_EVA_RX_REQUEST_OFFSET) == 1);
	return l->result == EVA_HFI_REPLY_PENDING ? -ETIMEDOUT : l->result;
}

#include "drain.inc"

static void reset_peer(void)
{
	assert(!locked && !leased);
	fault = late_fault = no_wfi = refuse_xo = not_ready = false;
	count = waits = samples = fail = error = 0;
#ifdef UKE_EVA_PROPERTY_POWER_PLANE
	refuse_power = false;
	power_commands = 0;
#endif
	ack = 0x0402104a;
	cookie = 42;
	reply_bytes = 44;
	status = BIT(30);
	dropped = stale_first = fatal_after = false;
	memset(header, 0, UKE_EVA_QUEUE_HEADER_BYTES);
	uke_eva_hfi_put(header + 12, UKE_EVA_QUEUE_BYTES / 4);
	dma = (struct uke_eva_dma){ .firmware_visible = true, .arp_iova = 0x50000000, .host = host };
	link = (struct uke_eva_vpu5){ .queues = &dma, .irqs_armed = true,
		.unmasked = true, .regs = registers };
}

static void init(void)
{
	reset_peer();
	assert(!uke_eva_vpu5_open_session(&link, 42));
	link.dme_state = UKE_EVA_DME_RUNNING;
}

static int finish_pair(void)
{
	int ret = uke_eva_vpu5_stop_dme(&link);
	return ret ?: uke_eva_vpu5_close_session(&link);
}

int main(void)
{
	const u32 sequence[] = { 0x10005, 0x10007, 0x04011001, 0x04011061,
		0x04011089, 0x04011002, 0x10008, 0x10002 };
#ifdef UKE_EVA_PROPERTY_POWER_PLANE
	reset_peer();
	refuse_power = true;
	assert(uke_eva_vpu5_open_session(&link, 42) == -EIO);
	assert(count == 1 && power_commands == 1 && !link.session_cookie && !waits);
	puts("EVA power plane command order, size, reserved word and refusal passed");
#endif
	init();
	assert(!finish_pair());
	assert(count == 8 && !memcmp(sent, sequence, sizeof(sequence)));
	assert(waits == 6 && samples == 2 && !link.session_cookie);
	for (int i = 0; i < 3; i++) {
		reset_peer();
		fail = sequence[i];
		assert(uke_eva_vpu5_open_session(&link, 42) == -EIO);
		assert(count == i + 1 && !link.session_cookie);
	}
	for (int i = 3; i < 8; i++) {
		init();
		fail = sequence[i];
		assert(finish_pair() == -EIO && count == i + 1 && dma.firmware_visible);
	}
	init();
	ack = 0x04021059;
	assert(finish_pair() == -ETIMEDOUT && count == 4);
	assert(link.dme_state == UKE_EVA_DME_RUNNING);
	init();
	cookie++;
	assert(finish_pair() == -ETIMEDOUT && count == 4);
	init();
	dropped = true;
	assert(finish_pair() == -ETIMEDOUT && count == 4);
	init();
	stale_first = true;
	assert(!finish_pair() && count == 8 && waits == 6);
	init();
	fatal_after = true;
	assert(finish_pair() == -EREMOTEIO && count == 4);
	init();
	reply_bytes -= 4;
	assert(finish_pair() == -EPROTO && count == 4);
	init();
	error = 1;
	assert(finish_pair() == -EREMOTEIO && count == 4);
	init();
	link.irqs_armed = false;
	assert(finish_pair() == -EHOSTDOWN && count == 3);
	init();
	dma.firmware_visible = false;
	assert(finish_pair() == -EHOSTDOWN && count == 3);
	init();
	late_fault = true;
	assert(finish_pair() == -EIO && count == 8 && samples == 1);
	init();
	no_wfi = true;
	assert(finish_pair() == -ETIMEDOUT && count == 7);
	init();
	status = 0;
	assert(finish_pair() == -ETIMEDOUT && count == 7);
	init();
	refuse_xo = true;
	assert(finish_pair() == -EBUSY && count == 7 && !samples);
	init();
	not_ready = true;
	assert(finish_pair() == -ETIMEDOUT && count == 8);
	init();
	status = BIT(8);
	assert(!finish_pair() && count == 7 && waits == 6);
	init();
	status = BIT(8);
	no_wfi = true;
	assert(finish_pair() == -ETIMEDOUT && count == 7);
	init();
	link.watchdog = 1;
	assert(eva_vpu5_prepare_idle(&link) == -EIO && !samples);
	init();
	link.result = -EREMOTEIO;
	assert(eva_vpu5_prepare_idle(&link) == -EREMOTEIO && !samples);
	init();
	fault = true;
	assert(finish_pair() == -EIO && count == 3);
	assert(!locked && !leased && dma.firmware_visible);
	puts("EVA flush, stop, close and firmware readiness checks passed");
}
