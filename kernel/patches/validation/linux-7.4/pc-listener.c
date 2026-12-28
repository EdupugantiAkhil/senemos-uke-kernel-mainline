// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the driver's static RPC recognition and the actual Uke counters. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t u64;
typedef uint32_t u32;
#define ERESTARTSYS 512
#define NSEC_PER_MSEC 1000000ULL
#define NSEC_PER_USEC 1000ULL
#define max(a, b) ((a) > (b) ? (a) : (b))
#define guard(type) (void)
static int values_lock;
static u64 now;
#define ktime_get_ns() (++now)

#include "listener.inc"

#define BAD ((int)0x8000040d)
#define UNSUPPORTED ((int)0x80000414)
static struct uke_rpc_session a, b;

static void begin(struct uke_rpc_session *s, enum uke_rpc_op op)
{
	uke_fw_fastrpc_begin(s, op);
}

static void end(struct uke_rpc_session *s, enum uke_rpc_op op, int result)
{
	uke_fw_fastrpc_invoke(10, result, s, op);
}

static void check(int calls, int errors, int interruptions, int shutdowns, int last)
{
	assert(!a.active && !b.active);
	assert(!htp.in_flight && htp.calls == calls);
	assert(htp.total_ns == calls * 10 && htp.latency_buckets[0] == calls);
	assert(htp.last_ns == 10 && htp.max_ns == 10);
	assert(htp.errors == errors && htp.last_error == last);
	assert(htp.interruptions == interruptions);
	assert(htp.listener_shutdowns == shutdowns);
	memset(&htp, 0, sizeof(htp));
}

static void pair(int first, int listener, int exit_result)
{
	begin(&a, UKE_RPC_LISTEN);
	begin(&a, UKE_RPC_EXIT);
	if (first) {
		end(&a, UKE_RPC_LISTEN, listener);
		end(&a, UKE_RPC_EXIT, exit_result);
	} else {
		end(&a, UKE_RPC_EXIT, exit_result);
		end(&a, UKE_RPC_LISTEN, listener);
	}
	assert(htp.peak_in_flight == 2 && htp.busy_ns == 1);
}

int main(void)
{
	assert(fastrpc_uke_op(USER_PD, 7, 0x06020200) == UKE_RPC_LISTEN);
	assert(fastrpc_uke_op(USER_PD, 4, 0x02000000) == UKE_RPC_EXIT);
	for (unsigned int bit = 0; bit < 32; bit++) {
		assert(fastrpc_uke_op(USER_PD, 4, 0x02000000 ^ (1U << bit)) == UKE_RPC_OTHER);
		assert(fastrpc_uke_op(USER_PD, 7, 0x06020200 ^ (1U << bit)) == UKE_RPC_OTHER);
	}
	assert(fastrpc_uke_op(USER_PD, 30, 0x06020200) == UKE_RPC_OTHER);
	assert(fastrpc_uke_op(0, 7, 0x06020200) == UKE_RPC_OTHER);
	assert(fastrpc_uke_op(0, 4, 0x02000000) == UKE_RPC_OTHER);

	for (int first = 0; first < 2; first++) {
		pair(first, BAD, 0);
		check(2, 0, 0, 1, 0);
		pair(first, 0, 0);
		check(2, 0, 0, 0, 0);
		pair(first, UNSUPPORTED, 0);
		check(2, 1, 0, 0, UNSUPPORTED);
		pair(first, BAD, -ETIMEDOUT);
		check(2, 2, 0, 0, first ? -ETIMEDOUT : BAD);
		pair(first, BAD, -EINTR);
		check(2, 1, 1, 0, BAD);
		pair(first, -ERESTARTSYS, 0);
		check(2, 0, 1, 0, 0);
	}

	/* Neither a different file nor an earlier exit is a match. */
	begin(&a, UKE_RPC_LISTEN);
	begin(&b, UKE_RPC_EXIT);
	end(&b, UKE_RPC_EXIT, 0);
	end(&a, UKE_RPC_LISTEN, BAD);
	begin(&b, UKE_RPC_LISTEN);
	end(&b, UKE_RPC_LISTEN, BAD);
	check(3, 2, 0, 0, BAD);

	begin(&a, UKE_RPC_EXIT);
	begin(&a, UKE_RPC_LISTEN);
	end(&a, UKE_RPC_EXIT, 0);
	end(&a, UKE_RPC_LISTEN, BAD);
	check(2, 1, 0, 0, BAD);

	begin(&a, UKE_RPC_LISTEN);
	begin(&a, UKE_RPC_EXIT);
	begin(&b, UKE_RPC_LISTEN);
	begin(&b, UKE_RPC_EXIT);
	end(&b, UKE_RPC_LISTEN, BAD);
	end(&a, UKE_RPC_EXIT, 0);
	end(&b, UKE_RPC_EXIT, -EIO);
	end(&a, UKE_RPC_LISTEN, BAD);
	check(4, 2, 0, 1, -EIO);

	/* No loss of an unrelated asynchronous failure or stale last_error. */
	begin(&a, UKE_RPC_LISTEN);
	begin(&a, UKE_RPC_EXIT);
	begin(NULL, UKE_RPC_OTHER);
	end(NULL, UKE_RPC_OTHER, UNSUPPORTED);
	end(&a, UKE_RPC_EXIT, 0);
	end(&a, UKE_RPC_LISTEN, BAD);
	check(3, 1, 0, 1, UNSUPPORTED);

	begin(&a, UKE_RPC_LISTEN);
	begin(&a, UKE_RPC_LISTEN);
	begin(&a, UKE_RPC_EXIT);
	end(&a, UKE_RPC_EXIT, 0);
	end(&a, UKE_RPC_LISTEN, BAD);
	end(&a, UKE_RPC_LISTEN, BAD);
	check(3, 2, 0, 0, BAD);

	begin(&a, UKE_RPC_LISTEN);
	begin(&a, UKE_RPC_EXIT);
	end(&a, UKE_RPC_LISTEN, BAD);
	assert(htp.in_flight == 1 && !htp.listener_shutdowns);
	begin(&a, UKE_RPC_EXIT);
	end(&a, UKE_RPC_EXIT, 0);
	end(&a, UKE_RPC_EXIT, 0);
	check(3, 1, 0, 0, BAD);

	begin(&a, UKE_RPC_LISTEN);
	begin(&a, UKE_RPC_EXIT);
	end(&a, UKE_RPC_EXIT, 0);
	begin(&a, UKE_RPC_LISTEN);
	end(&a, UKE_RPC_LISTEN, BAD);
	end(&a, UKE_RPC_LISTEN, BAD);
	check(3, 2, 0, 0, BAD);
	puts("PASS FastRPC listener shutdown, interleavings, isolation and errors");
}
