// SPDX-License-Identifier: GPL-2.0-only
/* Private guest PID 1. Run only under mobile-core.sh on its disposable disks. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-heap.h>
#include <linux/wrapfd.h>
#include <linux/dma-buf.h>
#include <linux/genetlink.h>
#include <linux/net_apf.h>
#include <stdint.h>
#include <linux/fs.h>
#include <linux/memfd.h>
#include <poll.h>
#include <netinet/in.h>
#include <net/if.h>
#include <stddef.h>
#include <sys/wait.h>
#include <sys/ptrace.h>
#include <sys/prctl.h>
#include <signal.h>
#include <sys/timerfd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/klog.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <sound/asound.h>

/* Signed modules are loaded in dependency order. */
static const char *const modules[] = {
#include "modules.inc"
};

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d %s (%m)\n", __LINE__, #x); \
	reboot(RB_POWER_OFF); abort(); } } while (0)

static char *read_text(const char *path)
{
	static char data[8192];
	int fd = open(path, O_RDONLY);
	ssize_t n;

	printf("Read %s\n", path);
	CHECK(fd >= 0);
	n = read(fd, data, sizeof(data) - 1);
	CHECK(n >= 0);
	data[n] = 0;
	close(fd);
	return data;
}

static void put(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY);

	printf("Set %s %s\n", path, text);
	CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text));
	close(fd);
}

static const char *scratch_disk(void)
{
	if (strstr(read_text("/sys/block/vda/serial"), "ACK-TEST-SWAP"))
		return "/dev/vda";
	CHECK(strstr(read_text("/sys/block/vdb/serial"), "ACK-TEST-SWAP"));
	return "/dev/vdb";
}

#ifndef MAP_PT_SHARED
#define MAP_PT_SHARED 0x200000
#endif

static int has_pte(const void *addr)
{
	uint64_t entry;
	int fd = open("/proc/self/pagemap", O_RDONLY);
	off_t offset = (uintptr_t)addr / sysconf(_SC_PAGESIZE) * sizeof(entry);

	CHECK(fd >= 0 && pread(fd, &entry, sizeof(entry), offset) == sizeof(entry));
	close(fd);
	return entry >> 63;
}

static int pt_shared(const void *addr)
{
	FILE *file = fopen("/proc/self/smaps", "r");
	char line[1024];
	unsigned long start, end;
	int found = 0, shared = -1;

	CHECK(file);
	while (fgets(line, sizeof(line), file)) {
		if (sscanf(line, "%lx-%lx", &start, &end) == 2)
			found = (uintptr_t)addr >= start && (uintptr_t)addr < end;
		if (found && !strncmp(line, "VmFlags:", 8)) {
			shared = !!strstr(line, " sp ");
			break;
		}
	}
	fclose(file);
	CHECK(shared >= 0);
	return shared;
}

static void ptshare_test(void)
{
	const size_t span = 2UL << 20, last = span - 4096;
	const int flags = MAP_PRIVATE | MAP_PT_SHARED;
	int fd = open("/ptshare", O_CREAT | O_EXCL | O_RDWR, 0600);
	int status, ready[2], resume[2];
	char token, *p;
	pid_t child;

	CHECK(fd >= 0 && !ftruncate(fd, span));
	CHECK(pwrite(fd, "a", 1, 0) == 1 && pwrite(fd, "b", 1, last) == 1);
	CHECK(mmap(NULL, span, PROT_WRITE, flags, fd, 0) == MAP_FAILED && errno == EINVAL);
	CHECK(mmap(NULL, 4096, PROT_READ, flags, fd, 0) == MAP_FAILED && errno == EINVAL);
	CHECK(mmap(NULL, span, PROT_READ, flags | MAP_ANONYMOUS, -1, 0) == MAP_FAILED);
	CHECK(mmap(NULL, span, PROT_READ, MAP_SHARED | MAP_PT_SHARED, fd, 0) == MAP_FAILED);
	CHECK(mmap(NULL, span, PROT_READ, flags | MAP_HUGETLB, fd, 0) == MAP_FAILED);
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		CHECK(!setuid(65534));
		CHECK(mmap(NULL, span, PROT_READ, flags, fd, 0) == MAP_FAILED && errno == EPERM);
		_exit(0);
	}
	CHECK(waitpid(child, &status, 0) == child && !status);
	p = mmap(NULL, span, PROT_READ, flags, fd, 0);
	CHECK(p != MAP_FAILED && !((uintptr_t)p % span) && pt_shared(p));
	CHECK(p[0] == 'a' && has_pte(p) && !has_pte(p + last));
	CHECK(!pipe(ready) && !pipe(resume));
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		CHECK(mmap(NULL, span, PROT_READ, flags, fd, 0) == MAP_FAILED && errno == EPERM);
		CHECK(pt_shared(p) && p[last] == 'b' && has_pte(p));
		CHECK(write(ready[1], "1", 1) == 1 && read(resume[0], &token, 1) == 1);
		CHECK(!has_pte(p + last) && p[last] == 'z');
		CHECK(!mprotect(p, 4096, PROT_READ | PROT_WRITE));
		CHECK(!pt_shared(p) && !pt_shared(p + last));
		p[0] = 'c';
		CHECK(p[0] == 'c');
		_exit(0);
	}
	CHECK(read(ready[0], &token, 1) == 1);
	/* Only the child touched the last page. A shared page cache alone
	 * would not install a PTE for that address in the parent. */
	CHECK(has_pte(p + last));
	CHECK(!ftruncate(fd, last) && !has_pte(p + last));
	CHECK(pwrite(fd, "z", 1, last) == 1);
	CHECK(write(resume[1], "1", 1) == 1);
	CHECK(waitpid(child, &status, 0) == child && !status);
	CHECK(pt_shared(p) && p[0] == 'a' && p[last] == 'z');
	/* A forced debugger write must first detach the child. */
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		CHECK(p[0] == 'a' && pt_shared(p));
		CHECK(!ptrace(PTRACE_TRACEME, 0, NULL, NULL));
		raise(SIGSTOP);
		CHECK(p[0] == 'x' && !pt_shared(p));
		_exit(0);
	}
	CHECK(waitpid(child, &status, 0) == child && WIFSTOPPED(status));
	CHECK(!ptrace(PTRACE_POKEDATA, child, p, (void *)(uintptr_t)'x'));
	CHECK(!ptrace(PTRACE_CONT, child, NULL, NULL));
	CHECK(waitpid(child, &status, 0) == child && !status);
	CHECK(pt_shared(p) && p[0] == 'a');

	/* Readers without rights to the file cannot observe other faults. */
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		CHECK(p[0] == 'a' && has_pte(p));
		close(fd);
		CHECK(!setuid(65534));
		/* setuid makes proc entries root-only. Restore access to this
		 * disposable child's own pagemap without granting file rights. */
		CHECK(!prctl(PR_SET_DUMPABLE, 1, 0, 0, 0));
		CHECK(p[0] == 'a' && !has_pte(p));
		_exit(0);
	}
	CHECK(waitpid(child, &status, 0) == child && !status);
	puts("PASS PTSHARE debugger write isolation and pagemap privacy");
	CHECK(!munmap(p + last, 4096) && !pt_shared(p));
	CHECK(!munmap(p, last));
	close(ready[0]);
	close(ready[1]);
	close(resume[0]);
	close(resume[1]);
	close(fd);
	CHECK(!unlink("/ptshare"));
	puts("PASS PTSHARE shared PTE, truncate, refault, fork COW, unmap and access checks");
}

static void huge_test(void)
{
	const size_t span = 1UL << 30;
	const int flags = MAP_SHARED | MAP_FIXED_NOREPLACE | MAP_NORESERVE;
	int fd, status;
	char *p;
	pid_t child;

	put("/proc/sys/vm/nr_hugepages", "1");
	CHECK(atoi(read_text("/proc/sys/vm/nr_hugepages")) == 1);
	fd = memfd_create("mobile", MFD_HUGETLB | MFD_HUGE_2MB);
	CHECK(fd >= 0 && !ftruncate(fd, span));
	p = mmap((void *)(32UL << 30), span, PROT_READ | PROT_WRITE, flags, fd, 0);
	CHECK(p != MAP_FAILED);
	p[0] = 55;
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		char *q = mmap((void *)(34UL << 30), span, PROT_READ | PROT_WRITE, flags, fd, 0);
		_exit(q == MAP_FAILED || q[0] != 55);
	}
	CHECK(waitpid(child, &status, 0) == child && !status);
	CHECK(!munmap(p, span));
	close(fd);
	put("/proc/sys/vm/nr_hugepages", "0");
	puts("PASS native aligned HugeTLB mappings across fork");
}
static void apf(void)
{
	struct {
		struct nlmsghdr h;
		struct genlmsghdr gen;
		struct nlattr a;
		char attr[32];
	} req = {
		.h = { .nlmsg_type = GENL_ID_CTRL, .nlmsg_flags = NLM_F_REQUEST },
		.gen = { .cmd = CTRL_CMD_GETFAMILY, .version = 1 },
		.a = { .nla_type = CTRL_ATTR_FAMILY_NAME, .nla_len = NLA_HDRLEN + sizeof(NET_APF_FAMILY_NAME) },
		.attr = NET_APF_FAMILY_NAME,
	};
	char buf[4096] __attribute__((aligned(8)));
	struct nlmsghdr *h = (void *)buf;
	struct nlattr *a = (void *)(buf + NLMSG_HDRLEN + GENL_HDRLEN);
	int fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	uint32_t lo = 1;

	CHECK(fd >= 0);
	req.h.nlmsg_len = NLMSG_HDRLEN + GENL_HDRLEN + NLA_ALIGN(req.a.nla_len);
	CHECK(send(fd, &req, req.h.nlmsg_len, 0) > 0);
	CHECK(recv(fd, buf, sizeof(buf), 0) > 0 && h->nlmsg_type == GENL_ID_CTRL);
	while (a->nla_type != CTRL_ATTR_FAMILY_ID) {
		CHECK(a->nla_len >= NLA_HDRLEN);
		a = (void *)((char *)a + NLA_ALIGN(a->nla_len));
		CHECK((char *)(a + 1) <= buf + h->nlmsg_len);
	}
	CHECK(a->nla_len == NLA_HDRLEN + sizeof(uint16_t));
	memcpy(&req.h.nlmsg_type, a + 1, sizeof(uint16_t));
	req.gen.cmd = NET_APF_CMD_GET_INFO;
	req.a.nla_type = NET_APF_A_IFINDEX;
	req.a.nla_len = NLA_HDRLEN + sizeof(lo);
	req.h.nlmsg_len = NLMSG_HDRLEN + GENL_HDRLEN + NLA_ALIGN(req.a.nla_len);
	memcpy(req.attr, &lo, sizeof(lo));
	CHECK(send(fd, &req, req.h.nlmsg_len, 0) > 0);
	CHECK(recv(fd, buf, sizeof(buf), 0) > 0 && h->nlmsg_type == NLMSG_ERROR);
	CHECK(((struct nlmsgerr *)NLMSG_DATA(h))->error == -EOPNOTSUPP);
	close(fd);
	puts("PASS net-apf rejects unsupported NIC");
}

static void dma_usage(void)
{
	struct dma_heap_allocation_data alloc = { .len = 4096, .fd_flags = O_RDWR };
	const char *path = "/proc/self/dmabuf";
	int h = open("/dev/dma_heap/system", O_RDWR), other;
	void *map;

	CHECK(h >= 0 && !strcmp(read_text(path), "buffers=0 bytes=0\n"));
	CHECK(!ioctl(h, DMA_HEAP_IOCTL_ALLOC, &alloc));
	other = dup(alloc.fd);
	map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, alloc.fd, 0);
	CHECK(other >= 0 && map != MAP_FAILED);
	CHECK(!strcmp(read_text(path), "buffers=1 bytes=4096\n"));
	close(other);
	close(alloc.fd);
	CHECK(!strcmp(read_text(path), "buffers=1 bytes=4096\n"));
	CHECK(!munmap(map, 4096));
	CHECK(!strcmp(read_text(path), "buffers=0 bytes=0\n"));
	close(h);
	puts("PASS DMA buffer accounting across descriptors, aliases and mappings");
}

static void test_sleep(void)
{
	struct itimerspec spec = { .it_value = { .tv_nsec = 700000000 } };
	int timer = timerfd_create(CLOCK_BOOTTIME_ALARM, TFD_CLOEXEC);
	int state = open("/sys/power/state", O_WRONLY);
	char *reason;
	int count;
	char value[32];

	CHECK(timer >= 0 && state >= 0);
	CHECK(!timerfd_settime(timer, 0, &spec, NULL));
	CHECK(write(state, "freeze", 6) < 0 && errno == EBUSY);
	close(timer);
	reason = read_text("/sys/kernel/wakeup_reasons/last_resume_reason");
	printf("Abort record %s\n", reason);
	CHECK(strstr(reason, "Abort:"));
	reason = read_text("/sys/kernel/wakeup_reasons/sleep_stats");
	CHECK(strstr(reason, "attempts=1 aborts=1") && strstr(reason, "retry_streak=1 "));
	sleep(1);
	count = atoi(read_text("/sys/power/wakeup_count"));
	snprintf(value, sizeof(value), "%d", count);
	put("/sys/power/wakeup_count", value);
	timer = timerfd_create(CLOCK_BOOTTIME_ALARM, TFD_CLOEXEC);
	spec.it_value.tv_sec = 4;
	CHECK(timer >= 0 && !timerfd_settime(timer, 0, &spec, NULL));
	CHECK(write(state, "freeze", 6) == 6);
	reason = read_text("/sys/kernel/wakeup_reasons/last_resume_reason");
	printf("IRQ record %s\n", reason);
	CHECK(strstr(reason, "rtc-pl031"));
	reason = read_text("/sys/kernel/wakeup_reasons/sleep_stats");
	printf("Sleep totals %s", reason);
	CHECK(strstr(reason, "attempts=2 aborts=1 short_sleeps=0 "));
	CHECK(strstr(reason, "retry_streak=0 ") && strstr(reason, "same_irq=1"));
	CHECK(!strstr(reason, "last_sleep_ns=0 ") && !strstr(reason, "suspend_peak_ns=0 "));
	CHECK(!strstr(reason, "resume_peak_ns=0 "));
	CHECK(atof(read_text("/sys/kernel/wakeup_reasons/last_suspend_time")) > 0);
	close(timer);
	close(state);
	puts("PASS suspend abort and userspace wakeup_count plus RTC wake");
}

#ifdef TEST_MOBILE_POLICY
int uke_mobile_test(void);
#endif

#define POLICY_FILE "/sys/kernel/uke_mobile/policy"
#define COUNT_FILE "/sys/kernel/uke_mobile/statistics"
#define ENABLE_FILE "/sys/kernel/uke_mobile/enabled"

static void flag(int fd, int expect)
{
	char fields[256] = {};
	struct pollfd desc = { .fd = fd, .events = POLLPRI };

	if (expect >= 0)
		CHECK(poll(&desc, 1, 2000) == 1 && (desc.revents & POLLPRI));
	CHECK(pread(fd, fields, sizeof(fields) - 1, 0) > 0);
	CHECK(strstr(fields, expect == 1 ? "protected=1 " : "protected=0 "));
	CHECK(strstr(fields, "doze=0 deep=0 "));
}

/* These are real ALSA, PM and sysfs calls in a virtual machine. No
 * simulated touch, lid switch, or panel state is passed to the kernel.
 */
static void policy_audio(void)
{
	struct snd_pcm_hw_params hw = { .rmask = ~0U };
	int capture, fd = open(POLICY_FILE, O_RDONLY);

	CHECK(fd >= 0);
	flag(fd, -1);
	CHECK(!strncmp(read_text(COUNT_FILE), "mode=unknown ", 13));
	capture = open("/dev/snd/pcmC0D0c", O_RDWR);
	CHECK(capture >= 0);
	memset(hw.masks, 0xff, sizeof(hw.masks));
	for (unsigned i = 0; i < sizeof(hw.intervals) / sizeof(hw.intervals[0]); i++)
		hw.intervals[i].max = ~0U;
#define SET_HW(key, value) do { \
	struct snd_interval *p = &hw.intervals[SNDRV_PCM_HW_PARAM_##key - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]; \
	p->min = p->max = (value); p->integer = 1; \
} while (0)
	SET_HW(CHANNELS, 2);
	SET_HW(RATE, 48000);
	SET_HW(PERIOD_SIZE, 4096);
	SET_HW(PERIODS, 8);
#undef SET_HW
	CHECK(!ioctl(capture, SNDRV_PCM_IOCTL_HW_PARAMS, &hw));
	CHECK(!ioctl(capture, SNDRV_PCM_IOCTL_PREPARE));
	CHECK(!ioctl(capture, SNDRV_PCM_IOCTL_START));
	flag(fd, 1);
	put(ENABLE_FILE, "0");
	flag(fd, 0);
	put(ENABLE_FILE, "1");
	flag(fd, 1);
	CHECK(!ioctl(capture, SNDRV_PCM_IOCTL_DROP));
	flag(fd, 0);
	close(capture);
	close(fd);
	CHECK(strstr(read_text(COUNT_FILE), "unbalanced=0\n"));
	puts("PASS mobile virtual kernel ALSA guard, sysfs notifications and live rollback");
}


static void wrapper_failure(void)
{
	int err = errno;
	static char log[65536];
	int n = klogctl(3, log, sizeof(log) - 1);

	if (n > 0) {
		log[n] = 0;
		for (char *line = strtok(log, "\n"); line; line = strtok(NULL, "\n"))
			if (strstr(line, "context_inode") || strstr(line, "anonclass=[wrapfd]"))
				puts(line);
	}
	errno = err;
}

static void heap(const char *path)
{
	struct dma_heap_allocation_data alloc = { .len = 4096, .fd_flags = O_RDWR };
	uint32_t out;
	uint64_t len = 8192;
	struct dma_heap_recycle_data recycle = {
		.fd_flags = O_RDWR | O_CLOEXEC, .in_count = 1, .out_count = 1,
		.in_fds_ptr = (uintptr_t)&alloc.fd, .out_fds_ptr = (uintptr_t)&out,
		.out_lens_ptr = (uintptr_t)&len,
	};
	struct wrapfd_wrap wrap = { .prot = PROT_READ };
	struct wrapfd_get_state state = {};
	int h = open(path, O_RDWR), w = open("/dev/wrapfd", O_RDWR), fd;
	unsigned char *map;

	printf("Exercise %s\n", path);
	CHECK(h >= 0 && w >= 0);
	CHECK(!ioctl(h, DMA_HEAP_IOCTL_ALLOC, &alloc));
	map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, alloc.fd, 0);
	CHECK(map != MAP_FAILED);
	map[42] = 87;
	CHECK(ioctl(h, DMA_HEAP_IOCTL_RECYCLE, &recycle) < 0 && errno == EBUSY);
	CHECK(!munmap(map, 4096));
	CHECK(!ioctl(h, DMA_HEAP_IOCTL_RECYCLE, &recycle));
	CHECK(fcntl(alloc.fd, F_GETFD) < 0 && errno == EBADF);
	wrap.fd = out;
	fd = ioctl(w, WRAPFD_DEV_IOC_WRAP, &wrap);
	if (fd < 0)
		wrapper_failure();
	CHECK(fd >= 0);
	CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
	CHECK(lseek(fd, 0, SEEK_END) == (off_t)len);
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_ACQUIRE_OWNERSHIP));
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_GET_STATE, &state));
	CHECK(state.state == WRAPFD_CONTENT_RDONLY);
	CHECK(mmap(NULL, len, PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED);
	map = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
	CHECK(map != MAP_FAILED && map[42] == 87 && !map[4138]);
	CHECK(mprotect(map, len, PROT_WRITE) < 0);
	CHECK(ioctl(fd, WRAPFD_DEV_IOC_EMPTY) < 0 && errno == EBUSY);
	CHECK(!munmap(map, len));
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_EMPTY));
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_GET_STATE, &state) && !state.state);
	close(fd);
	close(out);
	close(h);
	close(w);
	puts("PASS recycle rollback, reuse, zero extension and WrapFD");
}

static void monitor_test(void)
{
	struct dma_heap_allocation_data a = { .len = 4096, .fd_flags = O_RDWR };
	struct wrapfd_wrap wrap = { .prot = PROT_READ | PROT_WRITE };
	struct wrapfd_add_monitor watch = { .events = WRAPFD_EVENTS_MASK };
	struct wrapfd_del_monitor del = { .events = WRAPFD_EVENTS_MASK };
	struct wrapfd_load load = { .len = 4 };
	struct wrapfd_rewrap move = { .prot = PROT_READ };
	struct wrapfd_repopulate refill = {};
	struct wrapfd_event event = {};
	struct wrapfd_events query = { .len = 1, .arr = (uintptr_t)&event };
	int64_t id = -1;
	struct wrapfd_add_monitors add = { .monitors = {
		.len = 1, .arr = (uintptr_t)&watch, .results = (uintptr_t)&id,
	} };
	struct pollfd waiter = { .events = POLLIN };
	int h = open("/dev/dma_heap/system", O_RDWR), w = open("/dev/wrapfd", O_RDWR), fd, ro;
	char *p;

	CHECK(h >= 0 && w >= 0 && !ioctl(h, DMA_HEAP_IOCTL_ALLOC, &a));
	wrap.fd = a.fd;
	fd = ioctl(w, WRAPFD_DEV_IOC_WRAP, &wrap);
	if (fd < 0)
		wrapper_failure();
	CHECK(fd >= 0);
	CHECK(!fcntl(fd, F_GETFD));
	CHECK(lseek(fd, 0, SEEK_END) == 4096 && !lseek(fd, 0, SEEK_SET));
	CHECK(lseek(fd, 1, SEEK_SET) < 0 && errno == EINVAL);
	struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_RW };
	CHECK(!ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
	sync.flags |= DMA_BUF_SYNC_END;
	CHECK(!ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
	watch.fd = fd;
	waiter.fd = w;
	CHECK(!ioctl(w, WRAPFD_DEV_IOC_ADD_MONITOR, &add) && id > 0);
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_ACQUIRE_OWNERSHIP));
	for (int guest = 0; guest < 2; guest++) {
		int status;
		pid_t child;

		if (guest)
			CHECK(!ioctl(fd, WRAPFD_DEV_IOC_ALLOW_GUESTS));
		child = fork();
		CHECK(child >= 0);
		if (!child) {
			if (!guest) {
				CHECK(lseek(fd, 0, SEEK_END) < 0 && errno == EACCES);
				CHECK(ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync) < 0 && errno == EACCES);
			} else {
				CHECK(lseek(fd, 0, SEEK_END) == 4096);
				sync.flags = DMA_BUF_SYNC_READ;
				CHECK(!ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
				sync.flags |= DMA_BUF_SYNC_END;
				CHECK(!ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
				CHECK(ioctl(fd, WRAPFD_DEV_IOC_EMPTY) < 0 && errno == EPERM);
			}
			_exit(0);
		}
		CHECK(waitpid(child, &status, 0) == child && !status);
	}
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_PROHIBIT_GUESTS));
	load.fd = open("/sbin/init", O_RDONLY);
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_LOAD, &load));
	close(load.fd);
	p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
	CHECK(p != MAP_FAILED && !memcmp(p, "\177ELF", 4));
	CHECK(!munmap(p, 4096));
	CHECK(poll(&waiter, 1, 0) == 1);
	CHECK(!ioctl(w, WRAPFD_DEV_IOC_QUERY_EVENTS, &query));
	CHECK(query.count == 1 && event.id == (uint64_t)id &&
	      event.events == (WRAPFD_EVENT_MAP | WRAPFD_EVENT_UNMAP | WRAPFD_EVENT_OWN |
			       WRAPFD_EVENT_LOAD | WRAPFD_EVENT_LOAD_DONE));
	CHECK(!poll(&waiter, 1, 0));
	CHECK(ioctl(fd, WRAPFD_DEV_IOC_REWRAP, &move) < 0 && errno == EBUSY);
	close(a.fd);
	ro = ioctl(fd, WRAPFD_DEV_IOC_REWRAP, &move);
	CHECK(ro >= 0 && !fcntl(ro, F_GETFD));
	CHECK(lseek(fd, 0, SEEK_END) < 0 && errno == ENODATA);
	CHECK(ioctl(ro, DMA_BUF_SET_NAME, "guest") < 0 && errno == EACCES);
	p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, ro, 0);
	CHECK(p != MAP_FAILED && !p[0] && !p[1]);
	CHECK(!munmap(p, 4096));
	a.fd = 0;
	a.fd_flags |= O_CLOEXEC;
	CHECK(!ioctl(h, DMA_HEAP_IOCTL_ALLOC, &a));
	refill.fd = a.fd;
	refill.wrapfd = fd;
	CHECK(!ioctl(w, WRAPFD_DEV_IOC_REPOPULATE, &refill));
	CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
	CHECK(!ioctl(fd, WRAPFD_DEV_IOC_RELEASE_OWNERSHIP));
	del.id = id;
	add.monitors.arr = (uintptr_t)&del;
	CHECK(!ioctl(w, WRAPFD_DEV_IOC_DEL_MONITOR, &add) && id == 0);
	CHECK(!poll(&waiter, 1, 0));
	close(a.fd);
	close(ro);
	close(fd);
	close(w);
	close(h);
	puts("PASS WrapFD cloexec, seek, guest ACL, DMA sync, load, poll, zero and repopulate");
}

/* Load a compiled test policy in this disposable guest only. */
static void enforce_policy(void)
{
	struct stat st;
	int policy, load;
	void *data;

	policy = open("/policy.bin", O_RDONLY);
	CHECK(policy >= 0 && !fstat(policy, &st));
	CHECK(st.st_size > 0 && st.st_size < 64 * 1024 * 1024);
	data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, policy, 0);
	CHECK(data != MAP_FAILED);
	CHECK(!mount("selinuxfs", "/sys/fs/selinux", "selinuxfs", 0, NULL));
	if (!atoi(read_text("/sys/fs/selinux/enforce")))
		put("/sys/fs/selinux/enforce", "1");
	load = open("/sys/fs/selinux/load", O_WRONLY);
	CHECK(load >= 0 && write(load, data, st.st_size) == st.st_size);
	close(load);
	CHECK(!munmap(data, st.st_size));
	close(policy);
	CHECK(atoi(read_text("/sys/fs/selinux/enforce")) == 1);
	printf("SELinux context %s\n", read_text("/proc/self/attr/current"));
	puts("PASS SELinux policy loaded in enforcing mode");
}

int main(void)
{
	struct utsname uts;

	if (getpid() != 1)
		return 1;
	setbuf(stdout, NULL);
	CHECK(!uname(&uts));
	printf("Booted %s on %s\n", uts.release, uts.machine);
	CHECK(!mount("proc", "/proc", "proc", 0, NULL));
	CHECK(!mount("sysfs", "/sys", "sysfs", 0, NULL));
	if (access("/dev/null", F_OK))
		CHECK(!mount("devtmpfs", "/dev", "devtmpfs", 0, NULL));
	/* Refuse to proceed without the synthetic disk supplied by mobile.sh. */
	(void)scratch_disk();
	read_text("/sys/kernel/wakeup_reasons/last_resume_reason");
	read_text("/sys/kernel/wakeup_reasons/last_suspend_time");
	read_text("/proc/self/time_in_state");
	put("/proc/uid_procstat/set", "0 1");
	CHECK(strstr(read_text("/proc/uid_io/stats"), "0 "));
	CHECK(strstr(read_text("/proc/uid_cputime/show_uid_stat"), "0: "));
	put("/proc/uid_procstat/set", "0 0");
	apf();
	for (size_t i = 0; i < sizeof(modules) / sizeof(*modules); i++) {
		int fd = open(modules[i], O_RDONLY);

		printf("Load %s\n", modules[i]);
		CHECK(fd >= 0 && syscall(SYS_finit_module, fd, "", 0) == 0);
		close(fd);
	}
	policy_audio();
	CHECK(atoi(read_text("/proc/sys/kernel/sched_pelt_multiplier")) == 1);
	dma_usage();
	test_sleep();
	ptshare_test();
	huge_test();
#ifdef TEST_MOBILE_POLICY
	CHECK(!uke_mobile_test());
#endif
	if (!access("/policy.bin", F_OK))
		enforce_policy();
	heap("/dev/dma_heap/system");
	heap("/dev/dma_heap/system-uncached");
	monitor_test();
	puts("PASS mobile selected feature set");
	reboot(RB_POWER_OFF);
	return 1;
}
