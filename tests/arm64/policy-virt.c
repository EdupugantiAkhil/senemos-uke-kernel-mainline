// SPDX-License-Identifier: GPL-2.0-only
/* QEMU-only policy integration test. Keep the virt machine and devices.
 * Append the policy match strings in memory, never touch a board DTB.
 */
#include <libfdt.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
	static unsigned char tree[65536] __attribute__((aligned(8)));
	size_t size = fread(tree, 1, sizeof(tree), stdin);
	const char *ident;
	int len;

	if (ferror(stdin) || size == sizeof(tree) || fdt_check_full(tree, size))
		return 1;
	ident = fdt_getprop(tree, 0, "compatible", &len);
	if (!ident || len != sizeof("linux,dummy-virt") ||
	    memcmp(ident, "linux,dummy-virt", len))
		return 1;
	if (fdt_open_into(tree, tree, sizeof(tree)) ||
	    fdt_appendprop_string(tree, 0, "compatible", "xiaomi,uke") ||
	    fdt_appendprop_string(tree, 0, "compatible", "qcom,sm7675") ||
	    fdt_pack(tree))
		return 1;
	size = fdt_totalsize(tree);
	return fwrite(tree, 1, size, stdout) != size;
}
