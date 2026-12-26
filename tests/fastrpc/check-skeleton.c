// SPDX-License-Identifier: GPL-2.0-only
/* CPU oracle and ABI rejection checks. Never linked into the device client. */
#include <assert.h>
#include <stdio.h>
#include "uke-synx-skel.c"

int main(void)
{
	byte input[4096], intermediate[4096], output[4096];
	union argument a[2] = { { .buf = {input, 4096} }, { .buf = {intermediate, 4096} } };

	union argument open_args[3] = { { .buf = {input, 4} }, { .buf = {input, 20} } };

	assert(!uke_synx_skel_handle_invoke(0, 0x20001, open_args));
	assert(open_args[2].handle == 1);
	assert(!uke_synx_skel_handle_invoke(0, 0x1000010, open_args + 2));
	assert(uke_synx_skel_handle_invoke(2, 0x2010100, a));
	assert(uke_synx_skel_handle_invoke(1, 0, a));
	assert(uke_synx_skel_handle_invoke(1, 0x2010100, 0));
	for (int i = 0; i < 2; i++) {
		union argument save = a[i];

		a[i].buf.size--;
		assert(uke_synx_skel_handle_invoke(1, 0x2010100, a));
		a[i].buf.size += 2;
		assert(uke_synx_skel_handle_invoke(1, 0x2010100, a));
		a[i].buf.size--;
		a[i].buf.data = 0;
		assert(uke_synx_skel_handle_invoke(1, 0x2010100, a));
		a[i] = save;
	}
	for (unsigned int k = 0; k < 256; k++) {
		for (unsigned int i = 0; i < 4096; i++)
			input[i] = k + (i * i + i / 17);
		a[0].buf.data = input;
		a[1].buf.data = intermediate;
		assert(!uke_synx_skel_handle_invoke(1, 0x2010100, a));
		a[0].buf.data = intermediate;
		a[1].buf.data = output;
		assert(!uke_synx_skel_handle_invoke(1, 0x2010100, a));
		for (int i = 0; i < 4096; i++) {
			assert(intermediate[4095 - i] == (byte)(input[i] + 4112 - i));
			assert(output[i] == (byte)(input[i] + 33));
		}
	}
	puts("PASS host oracle: 256 two-pass vectors and argument rejection");
}
