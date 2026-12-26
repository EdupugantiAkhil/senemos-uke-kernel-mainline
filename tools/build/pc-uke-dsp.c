// SPDX-License-Identifier: GPL-2.0-only
/* Host harness. All messages, graph metadata and fence replies are synthetic. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include "fastrpc.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
#define BIT(n) (1U << (n))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define GENMASK(h, l) ((~0U << (l)) & (~0U >> (31 - (h))))
#define IS_ENABLED(x) 1
#define IS_REACHABLE(x) 1
#define le32_to_cpu(x) (x)
#include "ssc.inc"
#include "modules.inc"

static void sensor_test(void)
{
	u8 packet[UKE_SSC_MESSAGE_MAX + 23] = {
		4, 9, 0, 0x21, 0, 0, 0, 1, 8, 0, 7, 0, 0, 0, 0, 0, 0, 0,
		2, 0, 0, 0, 0, 10, 18, 9, 1, 0, 0, 0, 0, 0, 0, 0,
		17, 2, 0, 0, 0, 0, 0, 0, 0,
		18, 17, 13, 1, 0, 0, 0, 17, 9, 0, 0, 0, 0, 0, 0, 0, 26, 1, 42
	};
	struct uke_ssc_report r = {};
	struct uke_ssc_events events, old;
	struct uke_ssc_suid want = { 1, 2 };
	struct uke_ssc_view wire = { packet, 62 };
	u16 txn;

	packet[5] = wire.size - 7;
	packet[19] = wire.size - 21;
	packet[21] = wire.size - 23;
	for (int i = 0; i < 2; i++) {
		packet[3] = 0x21 + i;
		assert(!uke_ssc_qmi_report(wire, &r));
		assert(r.client == 7 && r.payload.data == packet + 23 && r.payload.size == 39);
		assert(!uke_ssc_unpack_events(r.payload, &events));
		assert(!uke_ssc_decode_events(r.payload, want, &old));
		assert(events.source.low == 1 && events.source.high == 2);
		assert(events.count == 1 && events.event[0].ticks == 9);
		assert(events.event[0].payload.data == &packet[61]);
		assert(events.event[0].payload.data == old.event[0].payload.data);
		assert(uke_ssc_decode_events(r.payload, (struct uke_ssc_suid){2, 1}, &old) == -ENOMSG);
	}
	for (size_t i = 0; i < wire.size; i++)
		assert(uke_ssc_qmi_report((struct uke_ssc_view){packet, i}, &r));
	for (size_t i = 0; i < wire.size; i++) {
		for (unsigned int bit = 0; bit < 8; bit++) {
			packet[i] ^= BIT(bit);
			int err = uke_ssc_qmi_validate(wire, false, &txn);
			int result = uke_ssc_qmi_report(wire, &r);

			assert(!!result == !!err);
			if (!result && !uke_ssc_unpack_events(r.payload, &events)) {
				assert(!uke_ssc_decode_events(r.payload, events.source, &old));
				assert(old.count == events.count);
			}
			packet[i] ^= BIT(bit);
		}
	}
	wire.size = sizeof(packet);
	packet[5] = 16;
	packet[6] = 64;
	packet[19] = 2;
	packet[20] = 64;
	packet[21] = 0;
	packet[22] = 64;
	assert(!uke_ssc_qmi_report(wire, &r));
	assert(r.payload.size == UKE_SSC_MESSAGE_MAX);
	assert(uke_ssc_qmi_report(wire, (void *)packet));
}

struct dma_fence { int refs, status; long wait; };
static struct dma_fence input;
static struct dma_fence *sync_file_get_fence(int fd)
{
	if (fd != 7)
		return NULL;
	input.refs++;
	return &input;
}
#define msecs_to_jiffies(x) (x)
#define dma_fence_get_status(f) ((f)->status)
#define dma_fence_put(f) ((f)->refs--)
#define dma_fence_wait_timeout(f, intr, timeout) ((f)->wait)
#include "fence.inc"
#define guard(x) (void)
#define values_lock input
#define ERESTARTSYS 512
#define max(a, b) ((a) > (b) ? (a) : (b))
static u64 now;
#define NSEC_PER_USEC 1000ULL
#define NSEC_PER_MSEC 1000000ULL
#define ktime_get_ns() now
static struct {
	u64 in_flight, peak_in_flight, busy_ns, busy_start;
	u64 calls, total_ns, last_ns, max_ns, interruptions, errors;
	u64 latency_buckets[5];
	int last_error;
} htp;
#include "load.inc"

static void rpc_test(void)
{
	struct fastrpc_invoke_fenced r = { .fence_fd = 7, .timeout_ms = 100 };

	_Static_assert(sizeof(r) == 24 && sizeof(r.invoke) == 16, "FastRPC UAPI");
	assert(FASTRPC_IOCTL_INVOKE_FENCED != FASTRPC_IOCTL_INVOKE);
	input.wait = 1;
	input.status = 1;
	assert(!fastrpc_wait_input(&r));
	input.status = -EIO;
	assert(fastrpc_wait_input(&r) == -EIO);
	input.status = 0;
	assert(fastrpc_wait_input(&r) == -EIO);
	input.wait = 0;
	assert(fastrpc_wait_input(&r) == -ETIMEDOUT);
	input.wait = -ERESTARTSYS;
	assert(fastrpc_wait_input(&r) == -ERESTARTSYS);
	r.timeout_ms = 0;
	assert(fastrpc_wait_input(&r) == -EINVAL);
	r.timeout_ms = 10001;
	assert(fastrpc_wait_input(&r) == -EINVAL);
	r.timeout_ms = 10000;
	r.fence_fd = -1;
	assert(fastrpc_wait_input(&r) == -EINVAL);
	assert(!input.refs);
	for (int i = 0; i < 10000; i++) {
		now += 100;
		uke_fw_fastrpc_begin();
		now += 5;
		uke_fw_fastrpc_begin();
		now += 8;
		uke_fw_fastrpc_invoke(13, -ERESTARTSYS);
		now += 2;
		uke_fw_fastrpc_invoke(10, i & 1 ? -EIO : 0);
	}
	assert(!htp.in_flight && htp.peak_in_flight == 2 && htp.busy_ns == 150000);
	assert(htp.calls == 20000 && htp.total_ns == 230000 && htp.interruptions == 10000);
	assert(htp.errors == 5000 && htp.last_error == -EIO);
	assert(htp.latency_buckets[0] == htp.calls);
	const u64 edges[] = { 100000, 1000000, 10000000, 100000000 };
	for (unsigned int i = 0; i < ARRAY_SIZE(edges); i++) {
		assert(uke_rpc_bucket(edges[i] - 1) == i);
		uke_fw_fastrpc_begin();
		now += edges[i];
		uke_fw_fastrpc_invoke(edges[i], i % 2 ? -EIO : 0);
		assert(htp.latency_buckets[i + 1] == 1);
	}
	assert(uke_rpc_bucket(UINT64_MAX) == 4);
	assert(htp.calls == 20004 && htp.errors == 5002 && !htp.in_flight);
	assert(htp.busy_ns == 111250000 && htp.total_ns == 111330000);
}

struct test_data { u32 size, data[256]; };
struct audioreach_module {
	u32 instance_id, module_id, max_op_port, num_connections;
	u32 src_mod_op_port_id[8], dst_mod_inst_id[8], dst_mod_ip_port_id[8];
	struct test_data *data;
	struct audioreach_module *next;
};
struct audioreach_container {
	u32 container_id, num_modules;
	struct audioreach_module *modules_list;
	struct audioreach_container *next;
};
struct audioreach_sub_graph {
	u32 sub_graph_id;
	struct audioreach_container *container_list;
	struct audioreach_sub_graph *next;
};
struct audioreach_graph_info { struct audioreach_sub_graph *sg_list; };
struct apm_mod_list_obj {
	u32 sub_graph_id, container_id, num_modules;
	struct { u32 module_id, instance_id; } mod_cfg[3];
};
#define list_for_each_entry(it, head, node) for ((it) = *(head); (it); (it) = (it)->next)
static bool powered;
#define q6apm_fs19xx_running() powered
#include "voice.inc"
#include "decoder.inc"

static void decoder_test(void)
{
	struct audioreach_module dec = { .instance_id = 5, .module_id = MODULE_ID_PLACEHOLDER_DECODER };
	struct audioreach_module ep = { .instance_id = 4, .module_id = MODULE_ID_WR_SHARED_MEM_EP,
					.next = &dec };
	struct audioreach_container c = { .container_id = 7, .num_modules = 2, .modules_list = &ep };
	struct apm_mod_list_obj obj = {};
	const u32 mids[] = { MODULE_ID_AAC_DEC, MODULE_ID_FLAC_DEC, 0 };

	for (size_t i = 0; i < ARRAY_SIZE(mids); i++) {
		apm_populate_module_list_obj(&obj, &c, 9, mids[i]);
		assert(obj.sub_graph_id == 9 && obj.container_id == 7 && obj.num_modules == 2);
		assert(obj.mod_cfg[0].module_id == MODULE_ID_WR_SHARED_MEM_EP);
		assert(obj.mod_cfg[1].module_id == (mids[i] ? mids[i] : MODULE_ID_PLACEHOLDER_DECODER));
		assert(obj.mod_cfg[1].instance_id == 5 && dec.module_id == MODULE_ID_PLACEHOLDER_DECODER);
	}
}

static void add_param(struct test_data *block, u32 iid, u32 id, u32 bytes)
{
	u32 *p = block->data + block->size / 4;

	p[0] = iid;
	p[1] = id;
	p[2] = bytes;
	block->size += 16 + ((bytes + 7) & ~7);
	assert(block->size <= sizeof(block->data));
}

static void voice_test(void)
{
	enum { N = ARRAY_SIZE(uke_voice_nodes) };
	struct audioreach_module mods[N] = {};
	struct test_data data[N] = {};
	struct audioreach_module mic = { .module_id = 0x07001011, .instance_id = 0x4168,
		.max_op_port = 1, .src_mod_op_port_id = {15}, .dst_mod_inst_id = {0x4161},
		.dst_mod_ip_port_id = {2} };
	struct audioreach_module ref = { .module_id = 0x07001011, .instance_id = 0x418e,
		.max_op_port = 1, .src_mod_op_port_id = {21}, .dst_mod_inst_id = {0x415f},
		.dst_mod_ip_port_id = {2} };
	struct audioreach_container vc = { UKE_VOICE_CONTAINER, N, mods, NULL };
	struct audioreach_container mc = { 0xe0000003, 1, &mic, NULL };
	struct audioreach_container rc = { 0xe0000088, 1, &ref, NULL };
	struct audioreach_sub_graph v = { UKE_VOICE_SG, &vc, NULL };
	struct audioreach_sub_graph m = { 0xb0000003, &mc, &v };
	struct audioreach_sub_graph r = { 0xb0000002, &rc, &m };
	struct audioreach_graph_info g = { &r };
	const u32 ids[] = { 0x26, 0x7c, 0x7d, 0x7f, 0x83, 0xa6, 0xa8, 0xaa, 0xab, 0xac, 0xb4 };
	const u32 sizes[] = { 4, 16, 104, 92, 20, 8, 4, 64, 20, 36, 220 };
	unsigned int refused = 0;

	for (unsigned int i = 0; i < N; i++) {
		const struct uke_voice_node *n = &uke_voice_nodes[i];
		struct audioreach_module *m = mods + i;
		u32 id = n->iid;

		m->instance_id = id;
		m->module_id = n->mid;
		m->next = i + 1 < N ? m + 1 : NULL;
		m->max_op_port = m->num_connections = id == 0x4125 ? 2 : 1;
		m->src_mod_op_port_id[0] = 1;
		m->dst_mod_inst_id[0] = n->destination;
		m->dst_mod_ip_port_id[0] = n->input;
		m->data = &data[i];
		if (id == 0x4125) {
			m->src_mod_op_port_id[1] = 3;
			m->dst_mod_inst_id[1] = 0x4127;
			m->dst_mod_ip_port_id[1] = 2;
			add_param(m->data, id, 0x080014ea, 4);
			add_param(m->data, id, 0x08001a60, 4);
		} else if (id == 0x4123 || id == 0x415f) {
			add_param(m->data, id, 0x0800101f, 4);
			add_param(m->data, id, 0x08001024, 8);
			add_param(m->data, id, 0x0800104d, 12);
		} else if (id == 0x412f) {
			for (size_t j = 0; j < ARRAY_SIZE(ids); j++)
				add_param(m->data, id, 0x08001000 + ids[j], sizes[j]);
		}
	}
	assert(uke_voice_check(&g) == -ENOLINK);
	powered = true;
	assert(!uke_voice_check(&g));
	g.sg_list = &m;
	assert(uke_voice_check(&g) == -ENODATA);
	g.sg_list = &r;
	for (unsigned int i = 0; i < N; i++) {
		struct audioreach_module *n = mods + i;

		for (unsigned int j = 0; j < n->max_op_port; j++) {
			n->dst_mod_ip_port_id[j] ^= 6;
			assert(uke_voice_check(&g));
			n->dst_mod_ip_port_id[j] ^= 6;
			refused++;
		}
		u32 sz = data[i].size;
		for (u32 j = 0; j < sz; j++) {
			data[i].size = j;
			assert(uke_voice_check(&g));
			refused++;
		}
		data[i].size = sz;
		if (sz) {
			for (int j = 0; j < 4; j++) {
				data[i].data[j] ^= 1;
				assert(uke_voice_check(&g));
				data[i].data[j] ^= 1;
				refused++;
			}
		}
	}
	assert(!uke_voice_check(&g));
	printf("Voice: %u malformed routes and parameter blocks refused\n", refused);
}

/* Exercise protection reads without issuing any I2C transactions. */
struct fs19xx_priv {
	u32 *regmap;
	bool require_protection;
	u32 applied_volume, volume_limit;
};
static int fault_at, reads;
static bool stuck, lose_owner;
static int regmap_read(u32 *map, u32 reg, u32 *value)
{
	if (++reads == fault_at)
		return -EIO;
	*value = map[reg];
	return 0;
}
static int regmap_write(u32 *map, u32 reg, u32 value)
{
	if (!stuck)
		map[reg] = value;
	if (lose_owner)
		powered = false;
	return 0;
}
#define fs19xx_note_status(dev, value) ((void)(value))
#define fs19xx_read_stable(dev, reg, value) regmap_read((dev)->regmap, reg, value)
#define of_machine_is_compatible(name) true
#define msleep(n) ((void)(n))
#include "amp.inc"

static void amplifier_test(void)
{
	u32 map[256] = {
		[FS19XX_REG_STATUS] = FS19XX_STATUS_HEALTHY,
		[FS19XX_REG_VOLCTRL] = (223 << 8) | 0xc0,
		[FS19XX_REG_SYSCTRL] = FS19XX_SYSCTRL_ALL_ON,
		[FS19XX_REG_TSCTRL] = FS19XX_TSCTRL_TSEN,
		[FS19XX_REG_DACCTRL] = FS19XX_DACCTRL_MUTE,
	};
	struct fs19xx_priv amp = { map, true, 223, 223 };

	powered = true;
	assert(!fs19xx_unmute_output(&amp));
	int count = reads;

	assert(count == 14);
	for (fault_at = 1; fault_at <= count; fault_at++) {
		reads = 0;
		map[FS19XX_REG_DACCTRL] = FS19XX_DACCTRL_MUTE;
		assert(fs19xx_unmute_output(&amp) == -EIO);
	}
	fault_at = 0;
	for (u32 b = 1; b <= FS19XX_STATUS_ALARMS; b <<= 1) {
		if (!(b & FS19XX_STATUS_ALARMS))
			continue;
		map[FS19XX_REG_STATUS] = FS19XX_STATUS_HEALTHY | b;
		assert(fs19xx_check_health(&amp, true) == -EIO);
	}
	map[FS19XX_REG_STATUS] = FS19XX_STATUS_HEALTHY;
	map[FS19XX_REG_DACCTRL] = FS19XX_DACCTRL_MUTE;
	stuck = true;
	assert(fs19xx_unmute_output(&amp) == -EIO);
	stuck = false;
	map[FS19XX_REG_VOLCTRL] = (243 << 8) | 0xc0;
	assert(fs19xx_unmute_output(&amp) == -ERANGE);
	map[FS19XX_REG_VOLCTRL] = (223 << 8) | 0xc0;
	lose_owner = true;
	assert(fs19xx_unmute_output(&amp) == -ENODATA);
	puts("FS19xx: 14 read failures, five status bits, mute, gain and owner loss passed");
}

int main(void)
{
	sensor_test();
	rpc_test();
	decoder_test();
	voice_test();
	amplifier_test();
	puts("SSC, FastRPC, input fences, AAC, FLAC and voice checks passed");
	return 0;
}
