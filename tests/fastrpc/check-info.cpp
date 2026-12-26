// SPDX-License-Identifier: GPL-2.0-only
// Exercise the comparison used by the device client with synthetic results.
#include <cassert>
#include "hardware.hpp"

int main()
{
	Hardware a = {6, 4, 1, 0, 4194304};
	Hardware b = a;

	assert(matches(a, b));
	b.padding = 123;
	assert(matches(a, b));
	++b.hvx;
	assert(!matches(a, b));
	b = a;
	++b.hmx;
	assert(!matches(a, b));
	b = a;
	++b.threads;
	assert(!matches(a, b));
	b = a;
	b.vtcm += 1ULL << 32;
	assert(!matches(a, b));
}
