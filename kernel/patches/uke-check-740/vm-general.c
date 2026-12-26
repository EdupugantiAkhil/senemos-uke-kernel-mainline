// SPDX-License-Identifier: GPL-2.0-only
/* Disposable ARM64 guest with no network adapter or physical USB controller. */
#include <errno.h>
#include <linux/landlock.h>
#include <linux/loop.h>
#include <linux/mptcp.h>
#include <linux/pkt_sched.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "general:%d %s: %s\n", __LINE__, #x, strerror(errno)); \
	return -1; } } while (0)

static int has_text(const char *path, const char *text)
{
	char data[8192];
	int fd = open(path, O_RDONLY);
	CHECK(fd >= 0);
	ssize_t n = read(fd, data, sizeof(data) - 1);
	close(fd);
	CHECK(n > 0);
	data[n] = 0;
	CHECK(strstr(data, text));
	return 0;
}

static int landlock_test(void)
{
	struct landlock_ruleset_attr rules = {
		.handled_access_fs = LANDLOCK_ACCESS_FS_READ_FILE,
	};
	int abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
	CHECK(abi > 0);
	CHECK(!has_text("/security/lsm", "landlock"));
	CHECK(!has_text("/security/lsm", "selinux"));
	int fd = open("/sbin/init", O_RDONLY);
	CHECK(fd >= 0);
	close(fd);
	pid_t child = fork();
	CHECK(child >= 0);
	if (!child) {
		int set = syscall(SYS_landlock_create_ruleset, &rules, sizeof(rules), 0);
		if (set < 0 || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
		    syscall(SYS_landlock_restrict_self, set, 0))
			_exit(1);
		close(set);
		_exit(open("/sbin/init", O_RDONLY) < 0 && errno == EACCES ? 0 : 2);
	}
	int status;
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
	fd = open("/sbin/init", O_RDONLY);
	CHECK(fd >= 0);
	close(fd);
	printf("PASS Landlock ABI %d, confined child denied, parent unaffected\n", abi);
	return 0;
}

static int optical(const char *image, const char *fs)
{
	int file = open(image, O_RDONLY);
	int loop = open("/dev/loop0", O_RDWR);
	CHECK(file >= 0 && loop >= 0);
	struct loop_config cfg = { .fd = file, .block_size = 2048,
				   .info.lo_flags = LO_FLAGS_READ_ONLY };
	CHECK(!ioctl(loop, LOOP_CONFIGURE, &cfg));
	CHECK(!mount("/dev/loop0", "/mnt", fs, MS_RDONLY | MS_NODEV | MS_NOSUID, NULL));
	if (!strcmp(fs, "iso9660"))
		CHECK(!has_text("/mnt/test.txt", "UKE"));
	CHECK(!umount("/mnt"));
	CHECK(!ioctl(loop, LOOP_CLR_FD, 0));
	close(loop);
	close(file);
	printf("PASS %s read-only mount and unmount\n", fs);
	return 0;
}

struct request {
	struct nlmsghdr hdr;
	union { struct ifinfomsg link; struct tcmsg tc; } msg;
	unsigned char data[256];
};

static struct rtattr *attr(struct request *req, int type, const void *value, size_t len)
{
	struct rtattr *a = (void *)((char *)req + NLMSG_ALIGN(req->hdr.nlmsg_len));
	a->rta_type = type;
	a->rta_len = RTA_LENGTH(len);
	if (len)
		memcpy(RTA_DATA(a), value, len);
	req->hdr.nlmsg_len = (char *)a - (char *)req + RTA_ALIGN(a->rta_len);
	return a;
}

static void end_attr(struct request *req, struct rtattr *a)
{
	a->rta_len = (char *)req + req->hdr.nlmsg_len - (char *)a;
}

static int apply(struct request *req)
{
	struct { struct nlmsghdr hdr; struct nlmsgerr err; char extra[512]; } reply = {};
	int sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
	CHECK(sock >= 0);
	req->hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL;
	req->hdr.nlmsg_seq = 1;
	CHECK(send(sock, req, req->hdr.nlmsg_len, 0) == req->hdr.nlmsg_len);
	CHECK(recv(sock, &reply, sizeof(reply), 0) >= (ssize_t)NLMSG_LENGTH(sizeof(reply.err)));
	close(sock);
	CHECK(reply.hdr.nlmsg_type == NLMSG_ERROR);
	errno = -reply.err.error;
	CHECK(!reply.err.error);
	return 0;
}

static int link_test(const char *kind, const char *name, unsigned int parent)
{
	struct request req = { .hdr.nlmsg_type = RTM_NEWLINK,
			       .hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct ifinfomsg)) };
	attr(&req, IFLA_IFNAME, name, strlen(name) + 1);
	if (parent)
		attr(&req, IFLA_LINK, &parent, sizeof(parent));
	struct rtattr *info = attr(&req, IFLA_LINKINFO, NULL, 0);
	attr(&req, IFLA_INFO_KIND, kind, strlen(kind) + 1);
	if (!parent) {
		struct rtattr *data = attr(&req, IFLA_INFO_DATA, NULL, 0);
		unsigned int id = 42;
		unsigned short port = htons(4789);
		attr(&req, IFLA_VXLAN_ID, &id, sizeof(id));
		attr(&req, IFLA_VXLAN_PORT, &port, sizeof(port));
		end_attr(&req, data);
	}
	end_attr(&req, info);
	CHECK(!apply(&req) && if_nametoindex(name));
	printf("PASS %s interface creation\n", kind);
	return 0;
}

static int network(void)
{
	struct ifreq lo = { .ifr_name = "lo" };
	int ctl = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(ctl >= 0 && !ioctl(ctl, SIOCGIFFLAGS, &lo));
	lo.ifr_flags |= IFF_UP;
	CHECK(!ioctl(ctl, SIOCSIFFLAGS, &lo));
	close(ctl);
	int server = socket(AF_INET, SOCK_STREAM, IPPROTO_MPTCP);
	int client = socket(AF_INET, SOCK_STREAM, IPPROTO_MPTCP);
	int v6 = socket(AF_INET6, SOCK_STREAM, IPPROTO_MPTCP);
	CHECK(server >= 0 && client >= 0 && v6 >= 0);
	struct sockaddr_in addr = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	socklen_t len = sizeof(addr);
	CHECK(!bind(server, (void *)&addr, len) && !listen(server, 1));
	CHECK(!getsockname(server, (void *)&addr, &len));
	CHECK(!connect(client, (void *)&addr, len));
	int peer = accept(server, NULL, NULL);
	char ch;
	CHECK(peer >= 0 && write(client, "M", 1) == 1 && read(peer, &ch, 1) == 1 && ch == 'M');
	struct mptcp_info m = {};
	len = sizeof(m);
	CHECK(!getsockopt(client, SOL_MPTCP, MPTCP_INFO, &m, &len));
	CHECK(!(m.mptcpi_flags & MPTCP_INFO_FLAG_FALLBACK));
	close(client); close(peer); close(server); close(v6);
	puts("PASS MPTCP loopback transfer without fallback and IPv6 socket");

	CHECK(!link_test("vxlan", "vx0", 0));
	unsigned int idx = if_nametoindex("vx0");
	CHECK(idx && !link_test("ipvlan", "ipvl0", idx));
	struct request q = { .hdr.nlmsg_type = RTM_NEWQDISC,
			     .hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct tcmsg)),
			     .msg.tc.tcm_ifindex = idx, .msg.tc.tcm_parent = TC_H_ROOT };
	attr(&q, TCA_KIND, "cake", 5);
	CHECK(!apply(&q));
	puts("PASS CAKE root qdisc");
	return 0;
}

static int general(void)
{
	if (mount("devtmpfs", "/dev", "devtmpfs", 0, NULL))
		CHECK(errno == EBUSY);
	CHECK(!mount("proc", "/proc", "proc", 0, NULL));
	CHECK(!mount("securityfs", "/security", "securityfs", 0, NULL));
	CHECK(!landlock_test());
	CHECK(!has_text("/proc/filesystems", "cifs"));
	CHECK(!has_text("/proc/filesystems", "smb3"));
	puts("PASS CIFS and SMB3 filesystem registration");
	CHECK(!optical("/test.iso", "iso9660"));
	CHECK(!optical("/test.udf", "udf"));
	CHECK(!mount("configfs", "/config", "configfs", 0, NULL));
	CHECK(!mkdir("/config/usb_gadget/test", 0700));
	const char *fn = "/config/usb_gadget/test/functions/midi2.0";
	CHECK(!mkdir(fn, 0700));
	CHECK(!access("/config/usb_gadget/test/functions/midi2.0/ep.0/block.0", F_OK));
	CHECK(!rmdir(fn) && !rmdir("/config/usb_gadget/test"));
	puts("PASS USB MIDI 2.0 configfs endpoint and function block");
	CHECK(!network());
	return 0;
}
