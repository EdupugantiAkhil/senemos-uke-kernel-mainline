// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>

// GGML b13548 htp_iface.idl hwinfo response in the ARM64 FastRPC stub.
struct Hardware {
	uint32_t threads, hvx, hmx, padding;
	uint64_t vtcm;
};
static_assert(sizeof(Hardware) == 24);

inline bool matches(const Hardware &a, const Hardware &b)
{
	return a.threads == b.threads && a.hvx == b.hvx && a.hmx == b.hmx && a.vtcm == b.vtcm;
}
