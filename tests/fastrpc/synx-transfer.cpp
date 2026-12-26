// SPDX-License-Identifier: GPL-2.0-only
// Non-secure CDSP USER_PD, one page per buffer, no CPU fallback.
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include <linux/sync_file.h>
#include "hardware.hpp"
namespace uapi {
#include <misc/fastrpc.h>
}
extern "C" {
#include <remote.h>
}

using namespace uapi;

constexpr size_t bytes = 4096;
constexpr unsigned scalars = REMOTE_SCALARS_MAKE(2, 1, 1);
static_assert(scalars == 0x2010100);
static_assert(sizeof(fastrpc_invoke_fenced) == 24);

[[noreturn]] static void fail(const char *stage, int error)
{
	fprintf(stderr, "FAIL stage=%s status=%d\n", stage, error);
	// No reuse, retry or manual freeing of potentially in-flight buffers.
	_Exit(1);
}

static int checked(int result, const char *stage)
{
	if (result < 0)
		fail(stage, -errno);
	return result;
}

// Only use the unique session opened by libcdsprpc in this process.
static int session_fd()
{
	struct stat target = {};
	checked(stat("/dev/fastrpc-cdsp", &target), "cdsp-node");
	if (!S_ISCHR(target.st_mode))
		fail("node-type", -ENODEV);
	DIR *dir = opendir("/proc/self/fd");
	if (!dir)
		fail("fd-table", -errno);
	int found = -1;
	while (dirent *entry = readdir(dir)) {
		char *end;
		long fd = strtol(entry->d_name, &end, 10);
		struct stat s = {};
		if (*end || fd < 3 || fstat(fd, &s) || !S_ISCHR(s.st_mode) ||
		    s.st_rdev != target.st_rdev)
			continue;
		if (found != -1)
			fail("ambiguous-session", -EBUSY);
		found = fd;
	}
	closedir(dir);
	return found;
}

struct Buffer {
	int fd;
	uint8_t *data;

	explicit Buffer(int device)
	{
		fastrpc_alloc_dma_buf b = {-1, 0, bytes};
		checked(ioctl(device, FASTRPC_IOCTL_ALLOC_DMA_BUFF, &b), "alloc");
		fd = b.fd;
		if (fd < 3)
			fail("dma-fd", -EBADF);
		checked(fcntl(fd, F_SETFD, FD_CLOEXEC), "dma-cloexec");
		data = static_cast<uint8_t *>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
						  MAP_SHARED, fd, 0));
		if (data == MAP_FAILED)
			fail("mmap", -errno);
	}
	Buffer(const Buffer &) = delete;
	Buffer &operator=(const Buffer &) = delete;
	~Buffer()
	{
		munmap(data, bytes);
		close(fd);
	}
};

static int submit(int dev, uint32_t handle, const Buffer &src, Buffer &dst,
		  bool async, int input)
{
	fastrpc_invoke_args args[] = {
		{uintptr_t(src.data), bytes, src.fd, 0},
		{uintptr_t(dst.data), bytes, dst.fd, 0},
	};
	fastrpc_invoke_fenced request = {{handle, scalars, uintptr_t(args)}, input, 2000};
	if (!async) {
		int rc = checked(ioctl(dev, FASTRPC_IOCTL_INVOKE, &request.invoke), "sync");
		if (rc)
			fail("sync-dsp", rc);
		return -1;
	}
	int fd = checked(ioctl(dev, FASTRPC_IOCTL_INVOKE_ASYNC, &request), "submit");
	if (!(checked(fcntl(fd, F_GETFD), "getfd") & FD_CLOEXEC))
		fail("cloexec", -EINVAL);
	return fd;
}

static void wait_result(int dev, int fd)
{
	pollfd p = {fd, POLLIN, 0};
	if (checked(poll(&p, 1, 12000), "poll") != 1 || p.revents != POLLIN)
		fail("wait", -ETIMEDOUT);
	sync_file_info info = {};
	checked(ioctl(fd, SYNC_IOC_FILE_INFO, &info), "sync-file");
	int state = checked(ioctl(dev, FASTRPC_IOCTL_SYNX_STATUS, &fd), "status");
	printf("synx=%d status=%d fences=%u\n", state, info.status, info.num_fences);
	if (state != FASTRPC_SYNX_SUCCESS || info.status != 1 || info.num_fences != 1)
		fail("completion", info.status);
}

// GGML b13548 htp_iface.idl method 8. Compare the hardware response
// with the same session's ordinary FastRPC call, ignoring padding.
static_assert(REMOTE_SCALARS_MAKE(8, 0, 1) == 0x08000100);

static void check_hardware(int dev, uint32_t handle)
{
	Buffer page(dev);
	Hardware baseline = {};
	fastrpc_invoke_args arg = {uintptr_t(&baseline), sizeof(baseline), -1, 0};
	fastrpc_invoke_fenced req = {{handle, REMOTE_SCALARS_MAKE(8, 0, 1), uintptr_t(&arg)},
				     -1, 2000};
	int rc = checked(ioctl(dev, FASTRPC_IOCTL_INVOKE, &req.invoke), "hwinfo-sync");
	if (rc || !baseline.threads || !baseline.hvx || !baseline.vtcm)
		fail("hwinfo-baseline", rc ? rc : -ENODATA);
	printf("baseline threads=%u hvx=%u hmx=%u vtcm=%llu\n", baseline.threads,
	       baseline.hvx, baseline.hmx, (unsigned long long)baseline.vtcm);
	memset(page.data, 0, bytes);
	arg.ptr = uintptr_t(page.data);
	arg.fd = page.fd;
	int fd = checked(ioctl(dev, FASTRPC_IOCTL_INVOKE_ASYNC, &req), "hwinfo-submit");
	wait_result(dev, fd);
	close(fd);
	Hardware result;
	memcpy(&result, page.data, sizeof(result));
	if (!matches(baseline, result))
		fail("hwinfo-result", -EIO);
}

int main(int argc, char **argv)
{
	setbuf(stdout, nullptr);
	if (argc != 2 || (strcmp(argv[1], "sync") && strcmp(argv[1], "async") && strcmp(argv[1], "hwinfo")))
		return 2;
	bool async = !strcmp(argv[1], "async");
	bool hardware = !strcmp(argv[1], "hwinfo");
	if (!getuid() || !geteuid() || sysconf(_SC_PAGESIZE) != bytes || session_fd() != -1)
		fail("session-preflight", -EPERM);
	remote_rpc_control_unsigned_module config = {CDSP_DOMAIN_ID, 1};
	int rc = remote_session_control(DSPRPC_CONTROL_UNSIGNED_MODULE, &config, sizeof(config));
	if (rc)
		fail("user-pd", rc);
	remote_handle h = 0;
	const char *uri = hardware ?
		"file:///libggml-htp-v73.so?htp_iface_skel_handle_invoke&_modver=1.0&_dom=cdsp" :
		"file:///libuke_synx_skel.so?uke_synx_skel_handle_invoke&_modver=1.0&_dom=cdsp";
	rc = remote_handle_open(uri, &h);
	if (rc || h <= 20)
		fail("open-skeleton", rc ? rc : -EINVAL);
	int dev = session_fd();
	if (dev < 0)
		fail("session", -ENODEV);
	printf("nonsecure-CDSP session present, mode=%s\n", argv[1]);
	if (hardware) {
		check_hardware(dev, h);
	} else {
		Buffer a(dev), b(dev), c(dev);
		uint8_t seed[bytes];
		if (getrandom(seed, bytes, 0) != bytes)
			fail("data", -EIO);
		memcpy(a.data, seed, bytes);
		memset(b.data, 0x55, bytes);
		memset(c.data, 0xaa, bytes);
		int first = submit(dev, h, a, b, async, -1);
		int second = submit(dev, h, b, c, async, first);
		if (async) {
			wait_result(dev, second);
			wait_result(dev, first);
			close(first);
			close(second);
		}
		size_t mismatches = 0;
		for (size_t i = 0; i < bytes; i++) {
			mismatches += a.data[i] != seed[i];
			mismatches += b.data[bytes - 1 - i] != uint8_t(seed[i] + 4112 - i);
			mismatches += c.data[i] != uint8_t(seed[i] + 4129);
		}
		if (mismatches)
			fail("byte-compare", mismatches);
	}
	rc = remote_handle_close(h);
	if (rc)
		fail("close", rc);
	if (hardware) {
		puts("PASS CDSP mode=hwinfo fields=4 mismatches=0");
		return 0;
	}
	printf("PASS CDSP mode=%s calls=2 input=4096 output=8192 mismatches=0\n", argv[1]);
}
