// SPDX-License-Identifier: GPL-2.0-only
/* FastRPC v1 scalar ABI. No remote services or persistent state. */
typedef unsigned char byte;
union argument {
	struct {
		byte *data;
		unsigned int size;
	} buf;
	unsigned long long handle;
};

#ifdef __hexagon__
_Static_assert(sizeof(union argument) == 8, "FastRPC DSP argument ABI");
#endif

int uke_synx_skel_handle_invoke(unsigned long long handle, unsigned int sc, union argument *a)
{
	/* Static token for the sole stateless interface. */
	if (!a)
		return 1;
	if (sc == 0x00020001 && !handle) {
		if (a[0].buf.size != 4 || !a[1].buf.size)
			return 1;
		a[2].handle = 1;
		return 0;
	}
	if (sc == 0x01000010 && !handle)
		return a[0].handle != 1;
	if (handle != 1 || sc != 0x02010100 || a[0].buf.size != 4096 || a[1].buf.size != 4096 ||
	    !a[0].buf.data || !a[1].buf.data || a[0].buf.data == a[1].buf.data)
		return 1;

	for (unsigned int i = 0; i < 4096; i++)
		a[1].buf.data[i] = a[0].buf.data[4095 - i] + 17 + i;
	return 0;
}
