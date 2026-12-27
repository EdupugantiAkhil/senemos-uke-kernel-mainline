// SPDX-License-Identifier: GPL-2.0-only
/* Private guest PID 1. Run only under mobile.sh on its disposable disks. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-heap.h>
#include <linux/dma-buf.h>
#include <linux/genetlink.h>
#include <linux/net_apf.h>
#include <linux/wrapfd.h>
#include <linux/zram_ioctl.h>
#include <stdint.h>
#include <linux/dm-ioctl.h>
#include <linux/dm-user.h>
#include <linux/fs.h>
#include <linux/memfd.h>
#include <linux/fuse.h>
#include <linux/bpf.h>
#include <poll.h>
#include <netinet/in.h>
#include <net/if.h>
#include <linux/netfilter_ipv4/ip_tables.h>
#include <linux/netfilter/xt_IDLETIMER.h>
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
#include <sys/swap.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <unistd.h>
#ifdef TEST_VIRT_MOBILE
#include <sound/asound.h>
#endif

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

static void reserve_test(void)
{
	const char *path = "/sys/module/cma_heap/parameters/gcma_pages";
	const char *stats = "/sys/module/cma_heap/parameters/gcma_stats";
	struct dma_heap_allocation_data extra = { .len = 4096, .fd_flags = O_RDWR };
	struct dma_heap_allocation_data alloc = { .len = 64 * 4096, .fd_flags = O_RDWR };
	int h = open("/dev/dma_heap/gcma", O_RDWR), ctrl;
	unsigned char *p;

	CHECK(h >= 0);
	CHECK(ioctl(h, DMA_HEAP_IOCTL_ALLOC, &alloc) < 0);
	put(path, "64");
	CHECK(!ioctl(h, DMA_HEAP_IOCTL_ALLOC, &alloc));
	CHECK(ioctl(h, DMA_HEAP_IOCTL_ALLOC, &extra) < 0 && errno == ENOMEM);
	CHECK(strstr(read_text(stats), "pages=64 used=64 peak=64 misses=1"));
	p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, alloc.fd, 0);
	CHECK(p != MAP_FAILED && p[0] == 0);
	p[0] = 91;
	ctrl = open(path, O_WRONLY);
	CHECK(ctrl >= 0 && write(ctrl, "0", 1) < 0 && errno == EBUSY);
	close(ctrl);
	CHECK(!munmap(p, 4096));
	close(alloc.fd);
	alloc.fd = 0;
	CHECK(!ioctl(h, DMA_HEAP_IOCTL_ALLOC, &alloc));
	p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, alloc.fd, 0);
	CHECK(p != MAP_FAILED && p[0] == 0);
	CHECK(!munmap(p, 4096));
	close(alloc.fd);
	CHECK(strstr(read_text(stats), "pages=64 used=0 peak=64 misses=1"));
	put(path, "0");
	close(h);
	puts("PASS contiguous reserve, busy refusal, zero reuse and release");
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

/* Only replace the pristine filter table in the private VM. */
static void netfilter_test(void)
{
	struct ipt_getinfo info = { .name = "filter" };
	struct ipt_get_entries *old;
	struct ipt_replace *new;
	struct xt_counters counters[4];
	struct ifreq ifr = { .ifr_name = "lo" };
	struct sockaddr_in dest = {
		.sin_family = AF_INET, .sin_port = htons(1234),
		.sin_addr.s_addr = htonl(INADDR_LOOPBACK),
	};
	struct {
		char name[15];
		uint8_t flags;
		uint64_t quota, master;
	} q = { .name = "probe", .quota = 4096 };
	struct idletimer_tg_info_v1 timer = { .timeout = 10, .label = "probe", .send_nl_msg = 1 };
	struct ipt_entry *entry;
	struct xt_entry_match *match;
	struct xt_entry_target *target;
	int fd = socket(AF_INET, SOCK_RAW, IPPROTO_RAW);
	int udp = socket(AF_INET, SOCK_DGRAM, 0);
	socklen_t len = sizeof(info);
	unsigned int pos, extra;
	char *dst;

	CHECK(fd >= 0 && udp >= 0);
	CHECK(!ioctl(udp, SIOCGIFFLAGS, &ifr));
	ifr.ifr_flags |= IFF_UP;
	CHECK(!ioctl(udp, SIOCSIFFLAGS, &ifr));
	CHECK(!getsockopt(fd, IPPROTO_IP, IPT_SO_GET_INFO, &info, &len));
	CHECK(info.num_entries == 4 && info.size < 4096);
	len = sizeof(*old) + info.size;
	old = calloc(1, len);
	CHECK(old);
	strcpy(old->name, "filter");
	old->size = info.size;
	CHECK(!getsockopt(fd, IPPROTO_IP, IPT_SO_GET_ENTRIES, old, &len));
	extra = sizeof(*entry) + sizeof(*match) + sizeof(q) + sizeof(*target) + sizeof(timer);
	len = sizeof(*new) + info.size + extra;
	new = calloc(1, len);
	CHECK(new);
	strcpy(new->name, "filter");
	new->num_entries = info.num_entries + 1;
	new->size = info.size + extra;
	new->valid_hooks = info.valid_hooks;
	new->num_counters = info.num_entries;
	new->counters = counters;
	pos = info.hook_entry[NF_INET_LOCAL_OUT];
	for (int i = 0; i < NF_INET_NUMHOOKS; i++) {
		new->hook_entry[i] = info.hook_entry[i] + (info.hook_entry[i] > pos ? extra : 0);
		new->underflow[i] = info.underflow[i] + (info.underflow[i] >= pos ? extra : 0);
	}
	dst = (void *)new->entries;
	memcpy(dst, old->entrytable, pos);
	memcpy(dst + pos + extra, (char *)old->entrytable + pos, info.size - pos);
	entry = (void *)(dst + pos);
	entry->next_offset = extra;
	entry->target_offset = sizeof(*entry) + sizeof(*match) + sizeof(q);
	match = (void *)entry->elems;
	match->u.user.match_size = sizeof(*match) + sizeof(q);
	match->u.user.revision = 3;
	strcpy(match->u.user.name, "quota2");
	memcpy(match->data, &q, sizeof(q));
	target = (void *)(dst + pos + entry->target_offset);
	target->u.user.target_size = sizeof(*target) + sizeof(timer);
	target->u.user.revision = 1;
	strcpy(target->u.user.name, "IDLETIMER");
	memcpy(target->data, &timer, sizeof(timer));
	CHECK(!setsockopt(fd, IPPROTO_IP, IPT_SO_SET_REPLACE, new, len));
	CHECK(atoi(read_text("/proc/net/xt_quota/probe")) == 4096);
	CHECK(sendto(udp, "test", 4, 0, (void *)&dest, sizeof(dest)) == 4);
	CHECK(atoi(read_text("/proc/net/xt_quota/probe")) < 4096);
	CHECK(atoi(read_text("/sys/class/xt_idletimer/timers/probe")) > 0);
	free(old);
	free(new);
	close(udp);
	close(fd);
	puts("PASS quota2 and IDLETIMER on loopback");
}
static const char *scratch_disk(void)
{
	if (strstr(read_text("/sys/block/vda/serial"), "ACK-TEST-SWAP"))
		return "/dev/vda";
	CHECK(strstr(read_text("/sys/block/vdb/serial"), "ACK-TEST-SWAP"));
	return "/dev/vdb";
}

static void dm_cmd(int ctrl, unsigned long cmd, const char *type, const char *args)
{
	char buf[2048] __attribute__((aligned(8))) = {};
	struct dm_ioctl *io = (void *)buf;
	struct dm_target_spec *spec = (void *)(io + 1);

	io->version[0] = DM_VERSION_MAJOR;
	io->data_size = sizeof(buf);
	io->data_start = sizeof(*io);
	strcpy(io->name, "mobile-test");
	if (cmd == DM_TABLE_LOAD) {
		io->target_count = 1;
		spec->length = 16384;
		strcpy(spec->target_type, type);
		strcpy((char *)(spec + 1), args);
		spec->next = (sizeof(*spec) + strlen(args) + 8) & ~7;
	}
	CHECK(!ioctl(ctrl, cmd, io));
}

static void dm_io(int ctrl)
{
	uint64_t range[2] = { 1 << 20, 2 << 20 };
	const char *state = "/sys/block/dm-0/bow/state";
	unsigned char page[4096] __attribute__((aligned(4096)));
	int fd, channel, status;
	pid_t server;

	puts("Exercise dm-bow");
	dm_cmd(ctrl, DM_DEV_CREATE, NULL, NULL);
	dm_cmd(ctrl, DM_TABLE_LOAD, "bow", scratch_disk());
	dm_cmd(ctrl, DM_DEV_SUSPEND, NULL, NULL);
	fd = open("/dev/dm-0", O_RDWR | O_DIRECT);
	CHECK(fd >= 0);
	CHECK(atoi(read_text(state)) == 0);
	CHECK(!ioctl(fd, BLKDISCARD, &range));
	put(state, "1");
	memset(page, 0x5a, sizeof(page));
	CHECK(pwrite(fd, page, sizeof(page), 4096) == sizeof(page));
	CHECK(!fsync(fd));
	put(state, "2");
	CHECK(atoi(read_text(state)) == 2);
	close(fd);
	dm_cmd(ctrl, DM_DEV_REMOVE, NULL, NULL);
	fd = open(scratch_disk(), O_RDONLY | O_DIRECT);
	CHECK(fd >= 0);
	memset(page, 0, sizeof(page));
	CHECK(pread(fd, page, sizeof(page), 4096) == sizeof(page) && page[0] == 0x5a);
	close(fd);
	puts("PASS dm-bow trim, checkpoint, write and commit");

	dm_cmd(ctrl, DM_DEV_CREATE, NULL, NULL);
	dm_cmd(ctrl, DM_TABLE_LOAD, "user", "0 16384 mobile");
	dm_cmd(ctrl, DM_DEV_SUSPEND, NULL, NULL);
	channel = open("/dev/dm-user/mobile", O_RDWR);
	CHECK(channel >= 0);
	server = fork();
	CHECK(server >= 0);
	if (!server) {
		struct dm_user_message *msg = calloc(1, sizeof(*msg) + sizeof(page));
		if (!msg || read(channel, msg, sizeof(*msg)) != sizeof(*msg) ||
		    msg->type != DM_USER_REQ_MAP_READ || msg->len != sizeof(page))
			_exit(13);
		msg->type = DM_USER_RESP_SUCCESS;
		memset(msg->buf, 0x64, sizeof(page));
		if (write(channel, msg, sizeof(*msg) + sizeof(page)) !=
		    (ssize_t)(sizeof(*msg) + sizeof(page)))
			_exit(14);
		_exit(0);
	}
	close(channel);
	fd = open("/dev/dm-0", O_RDONLY | O_DIRECT);
	CHECK(fd >= 0);
	CHECK(pread(fd, page, sizeof(page), 0) == sizeof(page) && page[0] == 0x64);
	CHECK(waitpid(server, &status, 0) == server && !status);
	close(fd);
	dm_cmd(ctrl, DM_DEV_REMOVE, NULL, NULL);
	puts("PASS dm-user userspace block read");
}

/* Exercise Linux PMD sharing prerequisites independently of Android PTSHARE. */
/* Local arm64 UAPI, independent of MAP_HUGETLB. */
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
static void dm_test(void)
{
	char buf[16384] __attribute__((aligned(8))) = {};
	struct dm_ioctl *io = (void *)buf;
	struct dm_target_versions *t;
	int bow = 0, user = 0, fd = open("/dev/mapper/control", O_RDWR);

	CHECK(fd >= 0);
	io->version[0] = DM_VERSION_MAJOR;
	io->data_size = sizeof(buf);
	io->data_start = sizeof(*io);
	CHECK(!ioctl(fd, DM_LIST_VERSIONS, io));
	t = (void *)(buf + io->data_start);
	for (;;) {
		bow |= !strcmp(t->name, "bow");
		user |= !strcmp(t->name, "user");
		if (!t->next)
			break;
		t = (void *)((char *)t + t->next);
	}
	CHECK(bow && user);
	dm_io(fd);
	close(fd);
	puts("PASS DM target registry");
}

static void freeze_during_lookup(void)
{
	struct itimerspec spec = { .it_value = { .tv_sec = 3 } };
	int timer = timerfd_create(CLOCK_BOOTTIME_ALARM, TFD_CLOEXEC);
	int state = open("/sys/power/state", O_WRONLY);
	char *stats;

	CHECK(timer >= 0 && state >= 0);
	CHECK(!timerfd_settime(timer, 0, &spec, NULL));
	CHECK(write(state, "freeze", 6) == 6);
	close(timer);
	close(state);
	stats = read_text("/sys/kernel/wakeup_reasons/sleep_stats");
	printf("FUSE sleep %s", stats);
	CHECK(strstr(stats, "attempts=3 aborts=1 short_sleeps=0 "));
	CHECK(strstr(stats, "same_irq=2"));
	puts("PASS suspend and repeated RTC wake during pending FUSE lookup");
}

static void fuse_test(void)
{
	struct bpf_insn insns[] = {
		{ .code = BPF_LDX | BPF_MEM | BPF_W, .dst_reg = 2, .src_reg = 1 },
		{ .code = BPF_ALU64 | BPF_MOV | BPF_K, .dst_reg = 0, .imm = 0 },
		{ .code = BPF_JMP | BPF_JSET | BPF_K, .dst_reg = 2, .imm = O_ACCMODE, .off = 5 },
		{ .code = BPF_LDX | BPF_MEM | BPF_W, .dst_reg = 2, .src_reg = 1,
		  .off = offsetof(struct bpf_fuse_ctx, operation) },
		{ .code = BPF_JMP | BPF_JEQ | BPF_K, .dst_reg = 2, .imm = BPF_FUSE_MMAP, .off = 3 },
		{ .code = BPF_LDX | BPF_MEM | BPF_DW, .dst_reg = 2, .src_reg = 1,
		  .off = offsetof(struct bpf_fuse_ctx, offset) },
		{ .code = BPF_JMP | BPF_JNE | BPF_K, .dst_reg = 2, .imm = 0, .off = 1 },
		{ .code = BPF_ALU64 | BPF_MOV | BPF_K, .dst_reg = 0, .imm = 1 },
		{ .code = BPF_JMP | BPF_EXIT },
	};
	char log[4096] = {}, opts[128], req[16384] __attribute__((aligned(8)));
	union bpf_attr attr = {
		.prog_type = BPF_PROG_TYPE_FUSE, .insns = (uintptr_t)insns, .insn_cnt = sizeof(insns) / sizeof(*insns),
		.license = (uintptr_t)"GPL", .log_buf = (uintptr_t)log,
		.log_size = sizeof(log), .log_level = 1,
	};
	struct fuse_backing_map map = { .flags = FUSE_BACKING_OPEN_BPF };
	struct fuse_in_header *in = (void *)req;
	int dev = open("/dev/fuse", O_RDWR), prog, id, status;
	pid_t child;

	CHECK(dev >= 0);
	insns[0].off = sizeof(struct bpf_fuse_ctx);
	CHECK(syscall(SYS_bpf, BPF_PROG_LOAD, &attr, sizeof(attr)) < 0);
	insns[0].off = 0;
	memset(log, 0, sizeof(log));
	prog = syscall(SYS_bpf, BPF_PROG_LOAD, &attr, sizeof(attr));
	if (prog < 0)
		puts(log);
	CHECK(prog >= 0);
	CHECK(!mkdir("/mnt", 0755));
	snprintf(opts, sizeof(opts), "fd=%d,rootmode=40000,user_id=0,group_id=0,default_permissions", dev);
	CHECK(!mount("mobile", "/mnt", "fuse", 0, opts));
	CHECK(read(dev, req, sizeof(req)) > 0 && in->opcode == FUSE_INIT);
	struct {
		struct fuse_out_header h;
		struct fuse_init_out init;
	} reply = {
		.h = { .len = sizeof(reply), .unique = in->unique },
		.init = { .major = FUSE_KERNEL_VERSION, .minor = FUSE_KERNEL_MINOR_VERSION,
			  .flags = FUSE_INIT_EXT, .flags2 = FUSE_PASSTHROUGH >> 32,
			  .max_stack_depth = 1, .max_write = 4096 },
	};
	CHECK(write(dev, &reply, sizeof(reply)) == sizeof(reply));
	map.fd = open("/backing", O_CREAT | O_EXCL | O_RDWR, 0600);
	CHECK(map.fd >= 0 && write(map.fd, "data", 4) == 4);
	map.padding = prog;
	map.flags = FUSE_BACKING_IO_BPF;
	CHECK(ioctl(dev, FUSE_DEV_IOC_BACKING_OPEN, &map) < 0 && errno == EINVAL);
	map.flags |= FUSE_BACKING_OPEN_BPF;
	id = ioctl(dev, FUSE_DEV_IOC_BACKING_OPEN, &map);
	CHECK(id > 0);
	close(map.fd);
	close(prog);
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		char magic[4];
		int fd = open("/mnt/probe", O_RDONLY);

		if (fd < 0 || read(fd, magic, 4) != 4 || memcmp(magic, "data", 4))
			_exit(11);
		if (pread(fd, magic, 1, 1) >= 0 || errno != EACCES)
			_exit(13);
		if (mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0) != MAP_FAILED || errno != EACCES)
			_exit(14);
		if (pread(fd, magic, 4, 0) != 4)
			_exit(15);
		close(fd);
		if (open("/mnt/probe", O_WRONLY) >= 0 || errno != EACCES)
			_exit(12);
		_exit(0);
	}
	for (;;) {
		struct pollfd pfd = { .fd = dev, .events = POLLIN };
		struct {
			struct fuse_out_header h;
			union {
				struct fuse_entry_out entry;
				struct fuse_open_out open;
				struct fuse_attr_out attr;
			} u;
		} resp = {};
		struct fuse_attr fa = { .ino = 2, .mode = S_IFREG | 0666, .nlink = 1, .size = 4096 };
		if (waitpid(child, &status, WNOHANG) == child)
			break;
		if (!poll(&pfd, 1, 50))
			continue;
		CHECK(read(dev, req, sizeof(req)) > 0);
		resp.h.unique = in->unique;
		resp.h.len = sizeof(resp.h);
		switch (in->opcode) {
		case FUSE_FORGET:
			continue;
		case FUSE_LOOKUP:
			if (strstr(read_text("/sys/kernel/wakeup_reasons/sleep_stats"),
				   "attempts=2 "))
				freeze_during_lookup();
			resp.u.entry.nodeid = 2;
			resp.u.entry.attr = fa;
			resp.u.entry.entry_valid = resp.u.entry.attr_valid = 60;
			resp.h.len += sizeof(resp.u.entry);
			break;
		case FUSE_GETATTR:
			resp.u.attr.attr = fa;
			if (in->nodeid == 1) {
				resp.u.attr.attr.ino = 1;
				resp.u.attr.attr.mode = S_IFDIR | 0755;
			}
			resp.h.len += sizeof(resp.u.attr);
			break;
		case FUSE_OPEN:
			resp.u.open.open_flags = FOPEN_PASSTHROUGH;
			resp.u.open.backing_id = id;
			resp.h.len += sizeof(resp.u.open);
			break;
		case FUSE_RELEASE:
		case FUSE_FLUSH:
			break;
		default:
			resp.h.error = -ENOSYS;
		}
		CHECK(write(dev, &resp, resp.h.len) == resp.h.len);
	}
	printf("FUSE client exit %d\n", status);
	CHECK(!status);
	CHECK(!ioctl(dev, FUSE_DEV_IOC_BACKING_CLOSE, &id));
	close(dev);
	CHECK(!umount2("/mnt", MNT_DETACH));
	CHECK(!unlink("/backing"));
	puts("PASS FUSE BPF open, read range, mmap and write decisions");
}
static void swap_test(void)
{
	const size_t bytes = 2 << 20;
	unsigned char header[4096] = {};
	int pidfd = syscall(SYS_pidfd_open, getpid(), 0);
	struct zram_android_ioc_process_range_writeback wb = { .pidfd = pidfd };
	struct zram_android_ioc_process_prefetch pf = { .pidfd = pidfd };
	unsigned char *p;
	int fd = open("/dev/zram0", O_RDWR);

	CHECK(pidfd >= 0 && fd >= 0);
	CHECK(ioctl(fd, ZRAM_ANDROID_IOC_GET_VERSION) == ZRAM_ANDROID_IOC_VERSION);
	CHECK(ioctl(fd, ZRAM_ANDROID_IOC_PROCESS_PREFETCH, &pf) < 0 && errno == ENODEV);
	close(fd);
	put("/sys/block/zram0/recomp_algorithm", "algo=zstd priority=1");
	CHECK(strstr(read_text("/sys/block/zram0/recomp_algorithm"), "[zstd]"));
	put("/sys/block/zram0/backing_dev", scratch_disk());
	put("/sys/block/zram0/disksize", "33554432");
	fd = open("/dev/zram0", O_RDWR);
	CHECK(fd >= 0);
	header[1024] = 1;
	header[1028] = 255;
	header[1029] = 31;
	memcpy(header + 4086, "SWAPSPACE2", 10);
	CHECK(write(fd, header, sizeof(header)) == sizeof(header));
	CHECK(!fsync(fd));
	CHECK(!swapon("/dev/zram0", 0));
	p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(p != MAP_FAILED);
	CHECK(!madvise(p, bytes, MADV_NOHUGEPAGE));
	for (size_t i = 0; i < bytes; i += 4096)
		p[i] = i / 4096 % 251 + 1;
	CHECK(!madvise(p, bytes, MADV_PAGEOUT));
	usleep(150000);
	put("/sys/block/zram0/idle", "all");
	put("/sys/block/zram0/recompress", "type=idle priority=1 max_pages=16");
	puts("PASS bounded idle zram recompression request");
	wb.start_addr = (uintptr_t)p;
	wb.size = 65536;
	CHECK(!ioctl(fd, ZRAM_ANDROID_IOC_PROCESS_RANGE_WRITEBACK, &wb));
	printf("Writeback %llu bytes\n", wb.written_bytes);
	CHECK(wb.written_bytes > 0 && wb.written_bytes <= wb.size && wb.next_addr);
	CHECK(!ioctl(fd, ZRAM_ANDROID_IOC_PROCESS_PREFETCH, &pf));
	printf("Prefetch %llu bytes\n", pf.read_bytes);
	CHECK(pf.size == sizeof(pf) && pf.read_bytes > 0);
	for (size_t i = 0; i < bytes; i += 4096)
		CHECK(p[i] == i / 4096 % 251 + 1);
	CHECK(!munmap(p, bytes));
	CHECK(!swapoff("/dev/zram0"));
	close(fd);
	put("/sys/block/zram0/reset", "1");
	close(pidfd);
	puts("PASS pidfd ZRAM data round trip");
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

static void daily_scheduler(void)
{
	const char *path = "/proc/sys/kernel/sched_pelt_multiplier";
	int fd, latency = 125, effective;

	CHECK(atoi(read_text(path)) == 1);
	put(path, "2");
	fd = open(path, O_WRONLY);
	CHECK(fd >= 0 && write(fd, "3", 1) == -1 && errno == EINVAL);
	close(fd);
	CHECK(atoi(read_text(path)) == 2);
	put(path, "4");
	CHECK(atoi(read_text(path)) == 4);
	usleep(20000);
	put(path, "1");
	fd = open("/dev/cpu_wakeup_latency", O_RDWR);
	CHECK(fd >= 0 && write(fd, &latency, sizeof(latency)) == sizeof(latency));
	CHECK(read(fd, &effective, sizeof(effective)) == sizeof(effective));
	CHECK(effective >= 0 && effective <= latency);
	latency = -2;
	CHECK(write(fd, &latency, sizeof(latency)) == -1 && errno == EINVAL);
	close(fd);
	puts("PASS PELT live updates, invalid input and wake latency QoS");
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

static void read_ahead(void)
{
	unsigned char vec[256], data[4096] = { 23 };
	int fd = open("/probe", O_CREAT | O_EXCL | O_RDWR, 0600);
	char *all, *one;
	unsigned int beyond = 0;
	unsigned long long uid[10];
	char *text;

	CHECK(fd >= 0);
	put("/proc/uid_procstat/set", "0 1");
	for (int i = 0; i < 256; i++)
		CHECK(write(fd, data, sizeof(data)) == sizeof(data));
	CHECK(!fsync(fd));
	put("/proc/uid_procstat/set", "0 0");
	text = read_text("/proc/uid_io/stats");
	CHECK(sscanf(text, "0 %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
		     &uid[0], &uid[1], &uid[2], &uid[3], &uid[4],
		     &uid[5], &uid[6], &uid[7], &uid[8], &uid[9]) == 10);
	CHECK(uid[5] >= 1048576 && uid[9] > 0);
	CHECK(!posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED));
	all = mmap(NULL, 1 << 20, PROT_READ, MAP_SHARED, fd, 0);
	one = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	CHECK(all != MAP_FAILED && one != MAP_FAILED);
	CHECK(!mincore(all, 1 << 20, vec) && !(vec[0] & 1));
	CHECK(!madvise(one, 4096, MADV_SEQUENTIAL));
	CHECK(*(volatile char *)one == 23);
	CHECK(!mincore(all, 1 << 20, vec) && (vec[0] & 1));
	for (int i = 1; i < 256; i++)
		beyond += !!(vec[i] & 1);
	printf("Resident pages beyond VMA %u\n", beyond);
	CHECK(beyond == 0);
	CHECK(!munmap(all, 1 << 20) && !munmap(one, 4096));
	close(fd);
	CHECK(!unlink("/probe"));
	puts("PASS VMA boundary and UID background write plus fsync");
}
/* Only the disposable, serial-checked scratch disk is reused for swap. */
static void flash_sleep(void)
{
	const char *disk = scratch_disk();
	char block[4096] = { 42 };
	int fd;

	CHECK(!mkdir("/flash", 0700));
	CHECK(!mount(disk, "/flash", "f2fs", 0, "background_gc=on,discard"));
	fd = open("/flash/record", O_CREAT | O_RDWR, 0600);
	CHECK(fd >= 0);
	for (int i = 0; i < 1024; i++)
		CHECK(write(fd, block, sizeof(block)) == sizeof(block));
	CHECK(!fsync(fd));
	CHECK(!ftruncate(fd, 4096));
	CHECK(!fsync(fd));
	close(fd);
	test_sleep();
	CHECK(!umount("/flash"));
	CHECK(!mount(disk, "/flash", "f2fs", MS_RDONLY, NULL));
	fd = open("/flash/record", O_RDONLY);
	memset(block, 0, sizeof(block));
	CHECK(fd >= 0 && read(fd, block, sizeof(block)) == sizeof(block));
	CHECK(block[0] == 42 && !read(fd, block, sizeof(block)));
	close(fd);
	CHECK(!umount("/flash"));
	puts("PASS F2FS suspend, truncate and read-only remount");
}

#ifdef TEST_MOBILE_POLICY
int uke_mobile_test(void);
#endif

#ifdef TEST_VIRT_MOBILE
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

static void policy_counts(void)
{
	char *c = read_text(COUNT_FILE);
	CHECK(strstr(c, "attempts=3 aborts=1 short=0 "));
	CHECK(strstr(c, "dark_sleep_ns=0 "));
	CHECK(strstr(c, "windows=0 unbalanced=0"));
	CHECK(strstr(c, "deep_ms=0 deep_entries=0"));
	puts("PASS mobile virtual kernel suspend accounting without a panel");
}
#endif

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
	CHECK(strtoul(read_text("/sys/kernel/mm/lru_gen/enabled"), NULL, 0) & 1);
	CHECK(atoi(read_text("/sys/kernel/mm/vma_readahead_boundary/enabled")) == 1);
	put("/sys/kernel/mm/vma_readahead_boundary/enabled", "0");
	CHECK(!atoi(read_text("/sys/kernel/mm/vma_readahead_boundary/enabled")));
	put("/sys/kernel/mm/vma_readahead_boundary/enabled", "1");
	read_text("/sys/kernel/wakeup_reasons/last_resume_reason");
	read_text("/sys/kernel/wakeup_reasons/last_suspend_time");
	read_text("/proc/self/time_in_state");
	put("/proc/uid_procstat/set", "0 1");
	CHECK(strstr(read_text("/proc/uid_io/stats"), "0 "));
	CHECK(strstr(read_text("/proc/uid_cputime/show_uid_stat"), "0: "));
	put("/proc/uid_procstat/set", "0 0");
	read_ahead();
	apf();
	for (size_t i = 0; i < sizeof(modules) / sizeof(*modules); i++) {
		int fd = open(modules[i], O_RDONLY);

		printf("Load %s\n", modules[i]);
		CHECK(fd >= 0 && syscall(SYS_finit_module, fd, "", 0) == 0);
		close(fd);
	}
	CHECK(!mount("configfs", "/sys/kernel/config", "configfs", 0, NULL));
	CHECK(!mkdir("/sys/kernel/config/usb_gadget/test", 0755));
	CHECK(!mkdir("/sys/kernel/config/usb_gadget/test/functions/accessory.test", 0755));
	CHECK(!rmdir("/sys/kernel/config/usb_gadget/test/functions/accessory.test"));
	CHECK(!rmdir("/sys/kernel/config/usb_gadget/test"));
#ifdef TEST_VIRT_MOBILE
	policy_audio();
#else
	CHECK(access("/sys/kernel/uke_mobile", F_OK) < 0 && errno == ENOENT);
#endif
	daily_scheduler();
	dma_usage();
	heap("/dev/dma_heap/system");
	heap("/dev/dma_heap/system-uncached");
	flash_sleep();
	swap_test();
	reserve_test();
	monitor_test();
	dm_test();
	netfilter_test();
	fuse_test();
	CHECK(strstr(read_text("/sys/kernel/wakeup_reasons/sleep_stats"), "attempts=3 "));
	ptshare_test();
	huge_test();
#ifdef TEST_MOBILE_POLICY
	CHECK(!uke_mobile_test());
#endif
#ifdef TEST_VIRT_MOBILE
	policy_counts();
#endif
	puts("PASS mobile");
	reboot(RB_POWER_OFF);
	return 1;
}
