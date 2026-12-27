// SPDX-License-Identifier: GPL-2.0-only
// Link-time stand-in. Never open an accelerator on the build host.
#include <linux/uke-eva.h>
#include <fcntl.h>
#include <sys/ioctl.h>

#include <cassert>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>

extern "C" int __real_open(const char *, int, ...);
static int device = -1;
static const char *mode = std::getenv("EVA_CASE");

extern "C" int __wrap_open(const char *name, int flags, ...)
{
	assert(mode && std::strcmp(mode, "no-open") && device == -1);
	assert(!std::strcmp(name, "/dev/uke-eva") && flags == (O_RDWR | O_CLOEXEC));
	if (!std::strcmp(mode, "denied")) {
		errno = EPERM;
		return -1;
	}
	device = __real_open("/dev/null", flags);
	assert(device >= 0);
	return device;
}

extern "C" int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	assert(device >= 0 && fd == device);
	device = -1;
	va_list ap;
	va_start(ap, cmd);
	auto *r = va_arg(ap, uke_eva_motion *);
	va_end(ap);
	assert(!r->reserved && !r->reserved2 && !r->flags);
	const bool direct = !std::strcmp(mode, "direct") || !std::strcmp(mode, "retained");
	if (direct) {
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
		assert(cmd == UKE_EVA_ESTIMATE_MOTION_DMABUF);
		assert(r->width == 3840 && r->height == 2160 && r->frame_bytes == 12533760);
		assert(r->frame[0] == 3 && r->frame[1] == 4);
		if (!std::strcmp(mode, "retained")) {
			errno = EOWNERDEAD;
			return -1;
		}
#else
		assert(false);
#endif
	} else {
		assert(cmd == UKE_EVA_ESTIMATE_MOTION);
		assert(r->width == 640 && r->height == 480 && r->frame_bytes == 460800);
		for (int i = 0; i < 2 && std::strcmp(mode, "translated"); i++) {
			auto p = reinterpret_cast<const unsigned char *>(uintptr_t(r->frame[i]));
			for (unsigned j = 0; j < r->frame_bytes; j++)
				assert(p[j] == (i ? 0x42 : 0x41));
		}
	}
	if (!std::strcmp(mode, "failure")) {
		errno = EIO;
		return -1;
	}
	r->flags = std::strcmp(mode, "invalid") ? 1 : 0;
	r->domain_width = !std::strcmp(mode, "domain") ? 0 : r->width / 2;
	r->domain_height = r->height / 2;
	double h[9] = {1, 0, -8, 0, 1, -4, 0, 0, 1};
	if (!std::strcmp(mode, "nan"))
		h[3] = std::numeric_limits<double>::quiet_NaN();
	if (!std::strcmp(mode, "divisor"))
		h[8] = -0.;
	if (!std::strcmp(mode, "crossing"))
		h[6] = -1. / 256.;
	if (!std::strcmp(mode, "overflow"))
		h[3] = std::numeric_limits<double>::max();
	if (!std::strcmp(mode, "perspective")) {
		r->domain_width = 160;
		h[6] = 1. / 1024.;
		h[1] = .25;
	}
	std::memcpy(r->matrix, h, sizeof(h));
	return 0;
}
