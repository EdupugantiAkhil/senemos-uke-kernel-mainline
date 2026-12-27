// SPDX-License-Identifier: GPL-2.0-only
// Read two packed NV12 frames or use two handed-off DMA-BUFs. No retries.
#include <linux/uke-eva.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <charconv>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>
#include "eva-translation.hpp"

static_assert(sizeof(uke_eva_motion) == 120);
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

static bool dimension(const char *s, __u32 &value)
{
	const auto end = s + std::strlen(s);
	const auto result = std::from_chars(s, end, value);
	return result.ec == std::errc{} && result.ptr == end;
}

// Conjugate the fitted centered transform into the input pixel coordinates.
// The last row is affine in x and y. Testing the four corners detects a
// vanishing homogeneous denominator anywhere in the picture.
static bool to_pixels(const uke_eva_motion &r, double (&h)[9])
{
	const double cx = r.domain_width * .5, cy = r.domain_height * .5;
	const double sx = double(r.domain_width) / r.width;
	const double sy = double(r.domain_height) / r.height;
	const double z = h[8] + (cx * h[6] + cy * h[7]);
	const double m[] = {
		h[0] - cx * h[6], (h[1] - cx * h[7]) * sy / sx,
		(h[2] + (cx * h[0] + cy * h[1] - cx * z)) / sx,
		(h[3] - cy * h[6]) * sx / sy, h[4] - cy * h[7],
		(h[5] + (cx * h[3] + cy * h[4] - cy * z)) / sy,
		sx * h[6], sy * h[7], z,
	};
	for (double v : m)
		if (!std::isfinite(v))
			return false;
	for (double x : {0., double(r.width - 1)}) {
		for (double y : {0., double(r.height - 1)}) {
			const double w = m[6] * x + m[7] * y + z;
			if (!std::isfinite(w) || w == 0 || std::signbit(w) != std::signbit(z))
				return false;
		}
	}
	std::memcpy(h, m, sizeof(h));
	return true;
}

int main(int argc, char **argv)
{
	uke_eva_motion r{};
	const bool pixels = argc > 3 && !std::strcmp(argv[argc-1], "--pixels");
	const bool translation = argc == 4 && !std::strcmp(argv[3], "--translation");
	const bool sparse = argc == 4 && !std::strcmp(argv[3], "--sparse-flow");
	const int count = argc - int(pixels || translation || sparse);
	const bool shared = count == 6 && !std::strcmp(argv[3], "--dmabuf");
	if ((count != 3 && !shared) || !dimension(argv[1], r.width) || !dimension(argv[2], r.height) ||
	    !((r.width == 640 && r.height == 480) || (r.width == 1280 && r.height == 720) ||
	      (r.width == 1920 && r.height == 1080) || (r.width == 3840 && r.height == 2160))) {
		std::fputs("usage: eva-motion WIDTH HEIGHT [--dmabuf REF_FD CURRENT_FD] [--pixels]\n"
			   "       eva-motion WIDTH HEIGHT (--translation | --sparse-flow) < packed.nv12\n", stderr);
		return 2;
	}
	unsigned long cmd = UKE_EVA_ESTIMATE_MOTION;
	std::vector<unsigned char> frames;
	if (shared) {
#ifdef UKE_EVA_ESTIMATE_MOTION_DMABUF
		__u32 a, b;
		if (!dimension(argv[4], a) || !dimension(argv[5], b) || a > INT_MAX ||
		    b > INT_MAX || a == b || fcntl(a, F_GETFD) < 0 || fcntl(b, F_GETFD) < 0) {
			std::fputs("expected two distinct open DMA-BUF descriptors\n", stderr);
			return 2;
		}
		cmd = UKE_EVA_ESTIMATE_MOTION_DMABUF;
		r.frame_bytes = r.width * ((r.height + 31) & ~31U) * 3 / 2;
		r.frame[0] = a;
		r.frame[1] = b;
#else
		std::fputs("build with EVA DMA-BUF headers first\n", stderr);
		return 2;
#endif
	} else {
		r.frame_bytes = r.width * r.height * 3 / 2;
		frames.resize(2 * r.frame_bytes);
		if (std::fread(frames.data(), 1, frames.size(), stdin) != frames.size() ||
		    std::getc(stdin) != EOF || std::ferror(stdin)) {
			std::fputs("expected exactly two complete NV12 frames\n", stderr);
			return 2;
		}
		r.frame[0] = reinterpret_cast<uintptr_t>(frames.data());
		r.frame[1] = r.frame[0] + r.frame_bytes;
	}
	const int fd = open("/dev/uke-eva", O_RDWR | O_CLOEXEC);
	if (fd == -1) {
		std::perror("open /dev/uke-eva");
		return 1;
	}
	if (ioctl(fd, cmd, &r) == -1) {
		const bool retained = shared && errno == EOWNERDEAD;
		if (retained)
			std::fputs("EVA shutdown incomplete. Quarantine both images until recovery.\n", stderr);
		else
			std::perror("EVA motion");
		close(fd);
		return retained ? 3 : 1;
	}
	if (close(fd) != 0) {
		std::perror("close /dev/uke-eva");
		return 1;
	}
	double h[9];
	std::memcpy(h, r.matrix, sizeof(h));
	bool valid = (r.flags & 1) && r.domain_width && r.domain_height && h[8] != 0;
	for (double v : h)
		valid &= std::isfinite(v);
	if (!valid || ((pixels || translation || sparse) && !to_pixels(r, h))) {
		std::fputs("invalid motion result\n", stderr);
		return 1;
	}
	if (sparse) {
		const auto flow = eva::sparse_flow(frames, r.width, r.height, h);
		if (!flow.count) {
			std::fputs("no consistent DME-guided vectors\n", stderr);
			return 1;
		}
		std::printf("sparse=%ux%u points=%d\n", r.width, r.height, flow.count);
		for (int i = 0; i < flow.count; i++) {
			const auto &p = flow.points[i];
			std::printf("%d %d %d %d\n", p.x, p.y, p.dx, p.dy);
		}
		return std::fflush(stdout) || std::ferror(stdout) ? 1 : 0;
	}
	if (translation) {
		const auto fit = eva::translation(frames, r.width, r.height, h);
		if (!fit) {
			std::fputs("no consistent DME-guided translation\n", stderr);
			return 1;
		}
		std::printf("translation=%ux%u dx=%d dy=%d support=%d/%d\n",
			    r.width, r.height, fit->dx, fit->dy, fit->support, fit->matches);
		return std::fflush(stdout) || std::ferror(stdout) ? 1 : 0;
	}
	if (pixels)
		std::printf("pixels=%ux%u flags=%08x", r.width, r.height, r.flags);
	else
		std::printf("domain=%ux%u flags=%08x", r.domain_width, r.domain_height, r.flags);
	for (double v : h)
		std::printf(" %.17g", v);
	std::putchar('\n');
	return std::fflush(stdout) || std::ferror(stdout) ? 1 : 0;
}
