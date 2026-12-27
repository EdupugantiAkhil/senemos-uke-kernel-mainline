// SPDX-License-Identifier: GPL-2.0-only
// Read exactly two packed NV12 frames from stdin. No automatic retries.
#include <linux/uke-eva.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

static_assert(sizeof(uke_eva_motion) == 120);
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

static bool dimension(const char *s, __u32 &value)
{
	const auto end = s + std::strlen(s);
	const auto result = std::from_chars(s, end, value);
	return result.ec == std::errc{} && result.ptr == end;
}

int main(int argc, char **argv)
{
	uke_eva_motion r{};
	if (argc != 3 || !dimension(argv[1], r.width) || !dimension(argv[2], r.height) ||
	    !((r.width == 640 && r.height == 480) || (r.width == 1280 && r.height == 720) ||
	      (r.width == 1920 && r.height == 1080) || (r.width == 3840 && r.height == 2160))) {
		std::fputs("usage: eva-motion WIDTH HEIGHT < pair.nv12\n", stderr);
		return 2;
	}
	r.frame_bytes = r.width * r.height * 3 / 2;
	std::vector<unsigned char> frames(2 * r.frame_bytes);
	if (std::fread(frames.data(), 1, frames.size(), stdin) != frames.size() ||
	    std::getc(stdin) != EOF || std::ferror(stdin)) {
		std::fputs("expected exactly two complete NV12 frames\n", stderr);
		return 2;
	}
	r.frame[0] = reinterpret_cast<uintptr_t>(frames.data());
	r.frame[1] = r.frame[0] + r.frame_bytes;
	const int fd = open("/dev/uke-eva", O_RDWR | O_CLOEXEC);
	if (fd == -1) {
		std::perror("open /dev/uke-eva");
		return 1;
	}
	if (ioctl(fd, UKE_EVA_ESTIMATE_MOTION, &r) == -1) {
		std::perror("UKE_EVA_ESTIMATE_MOTION");
		close(fd);
		return 1;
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
	if (!valid) {
		std::fputs("invalid motion result\n", stderr);
		return 1;
	}
	std::printf("domain=%ux%u flags=%08x", r.domain_width, r.domain_height, r.flags);
	for (double v : h)
		std::printf(" %.17g", v);
	std::putchar('\n');
	return std::fflush(stdout) || std::ferror(stdout) ? 1 : 0;
}
