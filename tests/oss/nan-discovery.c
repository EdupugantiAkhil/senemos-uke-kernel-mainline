// SPDX-License-Identifier: GPL-2.0-only
/* Foreground Uke NAN interoperability probe. One socket owns discovery until
 * the firmware stop indication. Do not log MACs or service information.
 * cc -O2 -Wall -Wextra -Werror nan-discovery.c -o nan-discovery
 * --self-test never creates a socket. Live usage requires an explicit role.
 */
#include <assert.h>
#include <endian.h>
#include <errno.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define VENDOR 0x001374U
#define NAN_EXT 171U
#define NAN_EVENT 12U
struct packet {
	struct nlmsghdr h;
	struct genlmsghdr g;
	unsigned char data[2048];
};

struct session {
	unsigned int ifindex, seq, matches;
	int fd, family_id, stopped, ack;
	uint16_t handle, role;
	const char *require_info;
};

static uint16_t read16(const unsigned char *p)
{
	return p[0] | (unsigned int)p[1] << 8;
}

static void put16(unsigned char *p, uint16_t value)
{
	p[0] = value;
	p[1] = value >> 8;
}

static size_t service(unsigned char *buf, const char *name, uint16_t role)
{
	size_t n = strlen(name);

	if (!n || n > 255 || n != strspn(name, "abcdefghijklmnopqrstuvwxyz"
			"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ||
	    (role != 3 && role != 9))
		return 0;
	memset(buf, 0, 20);
	put16(buf, role << 4 | 1);
	put16(buf + 2, 20 + n);
	put16(buf + 4, UINT16_MAX);
	put16(buf + 6, 2);
	put16(buf + 8, 30);
	put16(buf + 10, 1);
	/* Unsolicited publisher, active subscriber. */
	buf[12] = (role == 9);
	put16(buf + 18, n);
	memcpy(buf + 20, name, n);
	return 20 + n;
}

/* Service-specific information is public and unauthenticated. Only the
 * publisher transmits the tag. Subscribers check it locally on each match.
 */
static size_t tagged_service(unsigned char *buf, const char *name,
			     struct session *s, const char *tag)
{
	size_t n = service(buf, name, s->role);
	size_t len;

	s->require_info = NULL;
	if (!n || !tag)
		return n;
	len = strlen(tag);
	if (!len || len > 255 ||
	    strspn(tag, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != len)
		return 0;
	if (s->role == 9) {
		s->require_info = tag;
		return n;
	}
	put16(buf + n, 4);
	put16(buf + n + 2, len);
	memcpy(buf + n + 4, tag, len);
	put16(buf + 2, n + 4 + len);
	return n + 4 + len;
}

static int matches_info(const unsigned char *p, size_t n, const char *tag)
{
	int found = 0, addr = 0;

	while (n >= 4) {
		unsigned type = read16(p), len = read16(p + 2);
		if (len > n - 4)
			return 0;
		if (type == 4) {
			if (found || len > 255 ||
			    (tag && (len != strlen(tag) || memcmp(p + 4, tag, len))))
				return 0;
			found = 1;
		} else if (type == 8194) {
			if (addr || len != 6 || (p[4] & 1) || !memcmp(p + 4, (unsigned char[6]){}, 6))
				return 0;
			addr = 1;
		}
		p += 4 + len;
		n -= 4 + len;
	}
	return !n && addr && (!tag || found);
}

static void attr(struct packet *p, unsigned int type, const void *value, size_t len)
{
	struct nlattr a = { .nla_type = type, .nla_len = NLA_HDRLEN + len };
	unsigned char *dst = (unsigned char *)p + p->h.nlmsg_len;

	if (p->h.nlmsg_len + NLA_ALIGN(a.nla_len) > sizeof(*p))
		abort();
	memcpy(dst, &a, sizeof(a));
	memcpy(dst + NLA_HDRLEN, value, len);
	p->h.nlmsg_len += NLA_ALIGN(a.nla_len);
}

static void integer(struct packet *p, unsigned int type, uint32_t value)
{
	attr(p, type, &value, sizeof(value));
}

static const unsigned char *find(const unsigned char *data, size_t len,
				unsigned int type, size_t *size)
{
	const unsigned char *out = NULL;

	while (len >= NLA_HDRLEN) {
		struct nlattr a;
		memcpy(&a, data, sizeof(a));
		size_t step = NLA_ALIGN(a.nla_len);
		if (a.nla_len < NLA_HDRLEN || step > len)
			return NULL;
		if ((a.nla_type & NLA_TYPE_MASK) == type) {
			if (out)
				return NULL;
			out = data + NLA_HDRLEN;
			*size = a.nla_len - NLA_HDRLEN;
		}
		len -= step;
		data += step;
	}
	return len ? NULL : out;
}

static int is_u32(const unsigned char *data, size_t len, int type, uint32_t expected)
{
	size_t n = 0;
	const unsigned char *v = find(data, len, type, &n);
	return v && n == sizeof(expected) && !memcmp(v, &expected, n);
}

static int event(struct session *s, const unsigned char *p, size_t n)
{
	if (!p || n < 8 || read16(p + 2) != n || (p[0] & 15) != 1)
		return -EPROTO;
	int type = read16(p) >> 4, handle = read16(p + 4);
	if (type == 26 && n == 12)
		s->stopped = 1;
	if (type == s->role + 1 && n == 12 && read16(p + 6) == 2 &&
	    !read16(p + 8) && handle && handle != UINT16_MAX)
		s->handle = handle;
	if (s->handle && handle == s->handle && !s->stopped &&
	    (type == 13 || (type == 7 && s->role == 3))) {
		size_t off = type == 13 ? 16 : 12;
		if (n >= off && matches_info(p + off, n - off, s->require_info))
			s->matches++;
	}
	return 0;
}

static int parse(struct session *s, struct nlmsghdr *h)
{
	int here = h->nlmsg_seq == s->seq;
	if (h->nlmsg_type == NLMSG_ERROR && here) {
		struct nlmsgerr e;
		if (h->nlmsg_len < NLMSG_LENGTH(sizeof(e)))
			return -EPROTO;
		memcpy(&e, NLMSG_DATA(h), sizeof(e));
		s->ack = !e.error;
		return e.error;
	}
	if (h->nlmsg_len < NLMSG_LENGTH(GENL_HDRLEN))
		return -EPROTO;
	struct genlmsghdr *g = NLMSG_DATA(h);
	const unsigned char *a = (const unsigned char *)g + GENL_HDRLEN;
	size_t len = h->nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN), n = 0, count = 0;
	const unsigned char *v;

	if (h->nlmsg_type == GENL_ID_CTRL && here && g->cmd == CTRL_CMD_NEWFAMILY) {
		v = find(a, len, CTRL_ATTR_FAMILY_ID, &n);
		if (!v || n != 2)
			return -EPROTO;
		s->family_id = read16(v);
		return 0;
	}
	if (h->nlmsg_type != s->family_id || g->cmd != NL80211_CMD_VENDOR ||
	    !is_u32(a, len, NL80211_ATTR_VENDOR_ID, VENDOR) ||
	    !is_u32(a, len, NL80211_ATTR_VENDOR_SUBCMD, NAN_EVENT))
		return 0;
	v = find(a, len, NL80211_ATTR_VENDOR_DATA, &n);
	if (!v)
		return -EPROTO;
	v = find(v, n, 2, &count);
	return v ? event(s, v, count) : -EPROTO;
}

static long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		abort();
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static int receive(struct session *s, int listen)
{
	long long end = now() + (listen ? 15000 : 4000);
	while (listen || !s->ack) {
		struct pollfd f = { .fd = s->fd, .events = POLLIN };
		struct sockaddr_nl from = {};
		socklen_t alen = sizeof(from);
		_Alignas(struct nlmsghdr) unsigned char data[16384];
		int remaining = end - now();
		if (remaining <= 0)
			return listen ? 0 : -ETIMEDOUT;
		int result = poll(&f, 1, remaining);
		if (!result)
			return listen ? 0 : -ETIMEDOUT;
		if (result < 0)
			return -errno;
		int n = recvfrom(s->fd, data, sizeof(data), MSG_TRUNC, (void *)&from, &alen);
		if (n < 0)
			return -errno;
		if (!n || n > (int)sizeof(data) || alen != sizeof(from) || from.nl_pid)
			return -EPROTO;
		struct nlmsghdr *h = (void *)data;
		unsigned int left = n;
		while (NLMSG_OK(h, left)) {
			if (NLMSG_ALIGN(h->nlmsg_len) > left)
				return -EPROTO;
			int err = parse(s, h);
			if (err)
				return err;
			h = NLMSG_NEXT(h, left);
		}
		if (left || (s->stopped && listen))
			return -EPROTO;
		if (listen && s->matches)
			return 0;
	}
	return 0;
}

static int request(struct session *s, const unsigned char *msg, size_t n)
{
	struct sockaddr_nl kernel = { .nl_family = AF_NETLINK };
	struct packet p = {
		.h = { .nlmsg_type = msg ? s->family_id : GENL_ID_CTRL,
		       .nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK,
		       .nlmsg_seq = ++s->seq, .nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN) },
		.g = { .cmd = msg ? NL80211_CMD_VENDOR : CTRL_CMD_GETFAMILY, .version = 1 }
	};

	if (msg) {
		struct packet inner = { .h.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN) };
		int id = read16(msg) >> 4;
		attr(&inner, 1, msg, n);
		if (id == 22 || id == 24)
			integer(&inner, 2, id == 22 ? 1 : 2);
		if (id == 22)
			integer(&inner, 3, 2437);
		integer(&p, NL80211_ATTR_IFINDEX, s->ifindex);
		integer(&p, NL80211_ATTR_VENDOR_ID, VENDOR);
		integer(&p, NL80211_ATTR_VENDOR_SUBCMD, NAN_EXT);
		unsigned int bytes = inner.h.nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN);
		attr(&p, NL80211_ATTR_VENDOR_DATA | NLA_F_NESTED, inner.data, bytes);
	} else {
		attr(&p, CTRL_ATTR_FAMILY_NAME, "nl80211", sizeof("nl80211"));
	}
	s->ack = 0;
	if (sendto(s->fd, &p, p.h.nlmsg_len, 0, (void *)&kernel, sizeof(kernel)) < 0)
		return -errno;
	return receive(s, 0);
}

static int self_test(void)
{
	struct session s = { .role = 9, .family_id = 123 };
	unsigned char buf[534], ok[12] = { 0xa1,0,12,0,7,0,2 };
	unsigned char peer[26] = { 0xd1,0,26,0,7,0,[16]=2,32,6,0,2 };
	unsigned char tagged[34] = { 0xd1,0,34,0,7,0,[16]=2,32,6,0,2,
				     [26]=4,0,4,0,'u','k','e','1' };
	char limit[257];
	unsigned char stop[12] = { 0xa1,1,12 };
	struct packet p = { .h = { .nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN),
				    .nlmsg_type = 123 }, .g.cmd = NL80211_CMD_VENDOR };
	struct packet inner = { .h.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN) };
	assert(!service(buf, "", 3) && !service(buf, "a\nb", 9));
	assert(!service(buf, "test", 1));
	assert(service(buf, "test", 3) == 24 && buf[0] == 0x31 && !buf[12]);
	assert(service(buf, "test", 9) == 24 && buf[0] == 0x91 && buf[12]);
	for (size_t i = 0; i < sizeof(ok); i++)
		assert(event(&s, ok, i) < 0);
	attr(&inner, 2, ok, sizeof(ok));
	integer(&p, NL80211_ATTR_VENDOR_ID, VENDOR);
	integer(&p, NL80211_ATTR_VENDOR_SUBCMD, NAN_EVENT);
	attr(&p, NL80211_ATTR_VENDOR_DATA, inner.data, inner.h.nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN));
	assert(!parse(&s, &p.h) && s.handle == 7);
	assert(!event(&s, peer, sizeof(peer)) && s.matches == 1);
	peer[4]++;
	assert(!event(&s, peer, sizeof(peer)) && s.matches == 1);
	assert(tagged_service(buf, "test", &s, "uke1") == 24);
	assert(!event(&s, tagged, sizeof(tagged)) && s.matches == 2);
	tagged[33]++;
	assert(!event(&s, tagged, sizeof(tagged)) && s.matches == 2);
	tagged[33]--;
	for (size_t i = 0; i < sizeof(tagged); i++) {
		put16(tagged + 2, i);
		assert(event(&s, tagged, i) <= 0 && s.matches == 2);
	}
	assert(!tagged_service(buf, "test", &s, "bad\ntag"));
	assert(!tagged_service(buf, "test", &s, ""));
	s.role = 3;
	memset(limit, 'a', sizeof(limit));
	limit[256] = 0;
	assert(!tagged_service(buf, "test", &s, limit));
	limit[255] = 0;
	assert(tagged_service(buf, limit, &s, limit) == sizeof(buf));
	assert(read16(buf + 2) == sizeof(buf) && read16(buf + 275) == 4);
	assert(read16(buf + 277) == 255 && !memcmp(buf + 279, limit, 255));
	assert(!event(&s, stop, sizeof(stop)) && s.stopped);
	integer(&p, NL80211_ATTR_VENDOR_ID, VENDOR);
	assert(!is_u32(p.data, p.h.nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN),
		       NL80211_ATTR_VENDOR_ID, VENDOR));
	puts("PASS NAN framing, ownership, service info, handle matching and stop");
	return 0;
}

static int on_uke(void)
{
	unsigned char buf[512];
	FILE *file = fopen("/proc/device-tree/compatible", "rb");
	if (!file)
		return 0;
	size_t len = fread(buf, 1, sizeof(buf), file);
	int valid = feof(file) && !ferror(file);
	fclose(file);
	int board = 0, soc = 0;
	for (size_t i = 0; i < len;) {
		const char *str = (const char *)buf + i;
		size_t n = strnlen(str, len - i);
		if (i + n == len)
			return 0;
		board |= !strcmp(str, "xiaomi,uke");
		soc |= !strcmp(str, "qcom,sm7675");
		i += n + 1;
	}
	return valid && board && soc;
}

int main(int argc, char **argv)
{
	const unsigned char enable[] = {
		0x61,1,33,0,0,0,1,0,15,16,2,0,0,0,16,16,2,0,255,255,
		14,16,1,0,100,35,16,4,0,0x85,9,0,0
	};
	const unsigned char disable[] = { 0x81,1,8,0,0,0,3,0 };
	unsigned char payload[534];
	struct session s = {};
	if (argc == 2 && !strcmp(argv[1], "--self-test"))
		return self_test();
	if ((argc != 4 && argc != 5) || (strcmp(argv[2], "publish") && strcmp(argv[2], "subscribe"))) {
		fprintf(stderr, "Usage: %s IFACE publish|subscribe NAME [PUBLIC-TAG]\n", argv[0]);
		return 64;
	}
	s.role = !strcmp(argv[2], "publish") ? 3 : 9;
	size_t n = tagged_service(payload, argv[3], &s, argc == 5 ? argv[4] : NULL);
	if (!n || !on_uke() || !(s.ifindex = if_nametoindex(argv[1])))
		return 64;
	s.fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
	if (s.fd < 0)
		return 1;
	int err = request(&s, NULL, 0);
	if (!err && s.family_id <= GENL_ID_CTRL)
		err = -EPROTO;
	if (!err)
		err = request(&s, enable, sizeof(enable));
	if (!err) {
		err = request(&s, payload, n);
		if (!err && !s.handle)
			err = -EPROTO;
		if (!err && !s.matches)
			err = receive(&s, 1);
		if (!s.stopped) {
			int shutdown_err = request(&s, disable, sizeof(disable));
			if (shutdown_err || !s.stopped) {
				fputs("NAN shutdown unconfirmed\n", stderr);
				if (!err)
					err = shutdown_err ? shutdown_err : -ETIMEDOUT;
			}
		}
	}
	close(s.fd);
	if (err) {
		fprintf(stderr, "NAN: %s\n", strerror(-err));
		return 1;
	}
	printf("matches=%u stopped=%d\n", s.matches, s.stopped);
	return s.matches ? 0 : 2;
}
