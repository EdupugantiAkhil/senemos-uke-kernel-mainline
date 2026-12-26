#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Native fixtures for Uke on-demand telemetry. No live firmware or device access.
set -euo pipefail
linux=$(realpath -e "${1:?prepared Linux tree}")
work=$(mktemp -d)
trap 'find "$work" -depth -delete' EXIT
ssc="$linux/drivers/iio/common/uke-ssc"
scmi="$linux/drivers/firmware/arm_scmi/uke-cpucp-observe.c"
soc="$linux/drivers/soc/qcom"
wlan="$linux/drivers/net/wireless/ath/ath11k"
for item in BCN_MISS_OFFLOAD:3 STA_KEEP_ALIVE:29 WLAN_STATS_REPORT:111 \
            BEACON_RECEPTION_STATS:180 PEER_STATS_INFO:116 ARPNS_OFFLOAD:16 \
            MDNS_OFFLOAD:68 BPF_OFFLOAD:91; do
    grep -Eq "WMI_TLV_SERVICE_${item%:*} *= *${item#*:}," "$wlan/wmi.h"
    test "$(grep -Fc "UKE_SERVICE(${item%:*})," "$wlan/ahb.c")" = 1
done
{
cat <<'C'
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32, __le32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
#define S64_MIN INT64_MIN
#define NSEC_PER_USEC 1000
#define NSEC_PER_MSEC 1000000
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define cpu_to_le32(v) (v)
#define lower_32_bits(v) ((u32)(v))
#define upper_32_bits(v) ((u32)((v) >> 32))
static unsigned cpus = 8;
#define num_possible_cpus() cpus
#define memchr_inv(p,v,n) memcmp(p, (u8[4]){v}, n)
struct scmi_protocol_handle;
struct buf { u32 *unused; void *buf; size_t len; };
struct scmi_xfer { struct buf tx,rx; };
struct scmi_xfer_ops {
    int (*xfer_get_init)(const struct scmi_protocol_handle *,u32,size_t,size_t,struct scmi_xfer **);
    int (*do_xfer)(const struct scmi_protocol_handle *,struct scmi_xfer *);
    void (*xfer_put)(const struct scmi_protocol_handle *,struct scmi_xfer *);
};
struct scmi_protocol_handle { const struct scmi_xfer_ops *xops; };
static u32 tx[4], rx[9], param;
static unsigned allocated, freed, reply;
static int fault;
static struct scmi_xfer x;
static int get(const struct scmi_protocol_handle *ph,u32 cmd,size_t t,size_t r,struct scmi_xfer **out)
{
    assert(ph && cmd == 0x11 && t == 16 && (r == 8 || r == 36));
    allocated++;
    x.tx.buf = tx; x.rx.buf = rx; x.rx.len = r; *out = &x;
    return 0;
}
static int run(const struct scmi_protocol_handle *ph, struct scmi_xfer *p)
{
    assert(ph && p == &x && !tx[0] && tx[1] == 0x44435653 && tx[2] == 0x4331 && tx[3] == param);
    if (reply < p->rx.len) p->rx.len = reply;
    return fault;
}
static void put(const struct scmi_protocol_handle *ph, struct scmi_xfer *p)
{
    assert(ph && p == &x); freed++;
}
static const struct scmi_xfer_ops ops = { get, run, put };
static const struct scmi_protocol_handle ph = { &ops };
static u32 get_unaligned_le32(const void *p) { u32 v; memcpy(&v,p,4); return v; }
static u64 get_unaligned_le64(const void *p) { u64 v; memcpy(&v,p,8); return v; }
C
sed -n '/^#define UKE_/p; /^struct uke_perfstat_attributes {/,/^};/p
        /^struct uke_memlat_header {/,/^};/p
        /^static size_t uke_c1dcvs_size(/,/^}/p
        /^static int uke_cpucp_get(/,/^}/p' "$scmi"
sed -n '/^#define UKE_RM_\(TICKS\|RATE\)/p
        /^static u64 uke_rm_remaining(/,/^}/p
        /^static bool uke_rm_decode(/,/^}/p' "$soc/uke-cdsprm.c"
sed -n '/^static unsigned int uke_rpc_bucket(/,/^}/p' "$linux/arch/arm64/kernel/uke-firmware.c"
cat <<'C'
typedef uint64_t __le64;
#define __packed __attribute__((__packed__))
struct completion { int done; };
struct mutex { int unused; };
struct rpmsg_device { void *dev; };
typedef int spinlock_t;
#define dev_get_drvdata(p) (*(p))
#define spin_lock_irqsave(lock,flags) do { (void)(lock); (flags) = 1; } while (0)
#define spin_unlock_irqrestore(lock,flags) assert(flags)
#define complete(p) (++(p)->done)
#define ktime_get_boottime_ns() 993ULL
#undef static_assert
#define static_assert(x) _Static_assert(x, #x)
C
sed -n '/^#define UKE_SLEEP_VERSION/,/^static ssize_t sleepmon_state_show/ {
    /^static ssize_t sleepmon_state_show/!p
}' "$soc/uke_sleepmon.c"
cat <<'C'
#undef complete
static void adsp(void)
{
    struct uke_sleep m = {};
    struct rpmsg_device rp = { &m };
    struct uke_sleep_reply r = { .size=sizeof(r), .version=2, .feature=1 };
    u8 packet[sizeof(r)+1];
#define RX() do { memcpy(packet+1,&r,sizeof(r)); assert(!uke_sleep_rx(&rp,packet+1,sizeof(r),NULL,0)); } while (0)
    RX(); assert(m.generation == 1 && !m.resources.valid);
    r.version = 0; r.feature = 2; r.revision = 1; r.count = 16; r.result = 1;
    r.kfactor = 31; r.bandwidth[3] = 1ULL<<44; r.ahb[1] = 13;
    RX(); assert(m.late == 1 && !m.resources.valid);
    m.pending = true; RX();
    assert(!m.pending && !m.result && m.resources.valid && m.resources.kfactor == 31);
    assert(m.resources.bandwidth[3] == (1ULL<<44) && m.resources.ahb[1] == 13);
    r.feature = 1; r.version = 2; RX(); assert(!m.resources.valid && m.result == -ECONNRESET);
    r.feature = 2; r.count = 17; m.pending = true; RX();
    assert(m.result == -EPROTO && !m.resources.valid);
    r.count = 0; r.revision = 2; m.pending = true; RX();
    assert(!m.result && !m.resources.valid);
    r.version = 0; m.pending = true; RX(); assert(m.result == -EPROTO && !m.resources.valid);
    r.size--; m.pending = true; RX(); assert(m.pending && m.bad == 3 && !m.resources.valid);
    r.size++; r.feature = 1; r.version = 2; RX(); assert(m.expired && !m.pending);
#undef RX
}
C
sed '/^#include/d' "$ssc"/uke-ssc-protocol.{h,c}
sed -n '/^struct ssc_candidate {/,/^struct ssc_controller {/ { /^struct ssc_controller {/!p; }' "$ssc/uke-ssc-iio.c"
cat <<'C'
struct ssc_controller {
    struct ssc_discovery discovery[ARRAY_SIZE(ssc_candidates)], *discovering;
    struct uke_ssc_events *events;
    int discovery_done;
    int control, state; bool client_known;
    struct { bool have_suid; struct uke_ssc_suid suid; } sensor[1];
};
#define complete(p) (++*(p))
static bool ssc_uid_equal(struct uke_ssc_suid a, struct uke_ssc_suid b)
{ return a.low == b.low && a.high == b.high; }
C
sed -n '/^static void ssc_discovery_event(/,/^}/p' "$ssc/uke-ssc-iio.c"
cat <<'C'
#define SSC_SENSOR_COUNT 1
#define msecs_to_jiffies(x) (x)
#define lockdep_assert_held(x) ((void)0)
#define reinit_completion(p) (*(p)=0)
static unsigned mode, sent;
static bool ssc_current(struct ssc_controller *c) { return c->client_known; }
static unsigned wait_for_completion_timeout(int *p, unsigned ms) { assert(ms==500); return *p; }
static int ssc_request(struct ssc_controller *c, void *sensor, enum uke_ssc_command command,
                       struct uke_ssc_suid uid, const char *name, u32 rate, u32 batch)
{
    struct ssc_discovery *d = c->discovering;
    sent++;
    assert(!sensor && !rate && !batch && d && (d->metadata || !d->count));
    assert(!strcmp(d->status, "pending"));
    if(command == UKE_SSC_DISCOVER) {
        assert(name && uid.low == 0xababababababababULL);
        d->providers = mode==2 ? 0 : mode==3 ? 2 : 1;
        d->uid.low = 42;
    } else {
        assert(command == UKE_SSC_ATTRIBUTES && !name && uid.low == 42);
    }
    if (mode == 4) return 0;
    if (mode == 5) { c->client_known = false; c->discovering = NULL; }
    d->result = mode == 6 && d->metadata ? -ENODEV : 0;
    c->discovery_done = 1;
    return mode == 1 ? -EREMOTEIO : 0;
}
C
sed -n '/^static int ssc_discovery_query(/,/^}/p' "$ssc/uke-ssc-iio.c"
cat <<'C'
static void admissions(void)
{
    const char *states[] = {"metadata","error","absent","ambiguous","error",NULL,
                            "incompatible","error","incompatible"};
    for(mode = 0; mode < ARRAY_SIZE(states); mode++) {
        struct ssc_controller c = { .client_known = true };
        unsigned i = mode == 8 ? 5 : 0;
        struct ssc_discovery *d = &c.discovery[i];
        if (mode == 7) { c.sensor[0].have_suid = true; c.sensor[0].suid.low = 42; }
        sent = 0;
        int ret = ssc_discovery_query(&c,d,&ssc_candidates[i]);
        assert(!c.discovering);
        if (mode == 5) { assert(ret == -ENOTCONN); continue; }
        assert(!ret && !strcmp(d->status, states[mode]));
        if (mode == 1) assert(d->error == -EREMOTEIO && !d->count);
        if (mode == 4) assert(d->error == -ETIMEDOUT);
        if (mode == 7) assert(d->error == -EBUSY);
        assert(!ssc_discovery_query(&c,d,&ssc_candidates[i]));
        assert(sent == (mode == 0 || mode == 6 ? 2U : 1U));
    }
}
C
cat <<'C'
static void sensors(void)
{
    const struct uke_ssc_suid lookup = { 0xababababababababULL, 0xababababababababULL };
    struct uke_ssc_events events = { .count = 1 };
    struct ssc_controller c = { .events = &events };
    struct uke_ssc_suids ids;
    struct uke_ssc_attributes attrs;
    u8 on[256], off[256], empty[80] = { 10 };
    size_t a, b;
    assert(ARRAY_SIZE(ssc_candidates) == 6);
    for (size_t i = 0; i < ARRAY_SIZE(ssc_candidates); i++) {
        const char *name = ssc_candidates[i].name;
        assert(!uke_ssc_encode_timed_request(UKE_SSC_LOOKUP, lookup, name,0,0,on,256,&a));
        assert(!uke_ssc_encode_timed_request(UKE_SSC_DISCOVER, lookup, name,0,0,off,256,&b));
        assert(a == b && a > 4 && on[a-4] == 16 && on[a-3] == 1);
        on[a-3] = 0; assert(!memcmp(on,off,a));
        assert(uke_ssc_encode_timed_request(UKE_SSC_DISCOVER, lookup, name,0,1,off,256,&b) < 0);
        c.discovering = &c.discovery[i];
        empty[1] = strlen(name); memcpy(empty+2,name,empty[1]);
        events.event[0].payload = (struct uke_ssc_view){empty, empty[1]+2U};
        c.discovery_done = 0;
        events.event[0].message = 768;
        empty[2] = '!'; ssc_discovery_event(&c,true,&ids,&attrs);
        assert(!c.discovery_done);
        empty[2] = name[0]; ssc_discovery_event(&c,true,&ids,&attrs);
        assert(c.discovery_done == 1 && !c.discovering->result && !c.discovering->providers);
        ssc_discovery_event(&c,true,&ids,&attrs);
        assert(c.discovery_done == 1 && !c.discovering->status);
        c.discovering->metadata = true; c.discovering->received = false;
        c.discovering->uid.low = 13; events.event[0].message = 130;
        ssc_discovery_event(&c,false,&ids,&attrs); assert(c.discovery_done == 1);
        events.source.low = 13; ssc_discovery_event(&c,false,&ids,&attrs);
        assert(c.discovery_done == 2 && c.discovering->result == -EREMOTEIO);
        events.source.low = 0;
    }
}
int main(void)
{
    u32 out[8], m[] = { 2, 1, 101, 0, 20 };
    u64 end;
    for (param = 0; param < 9; param++) {
        int bytes = param == 3 || param == 4 ? 32 : 4;
        unsigned prev = allocated;
        if (!param || param > 6) {
            assert(uke_cpucp_get(&ph,UKE_C1DCVS_ALGO,param,NULL,0,out,4)==-EINVAL);
            assert(allocated == prev); continue;
        }
        assert(uke_cpucp_get(&ph,UKE_C1DCVS_ALGO,param,out,4,out,bytes)==-EINVAL);
        assert(uke_cpucp_get(&ph,UKE_C1DCVS_ALGO,param,NULL,0,out,0)==-EINVAL);
        assert(allocated == prev);
        for (reply = 0; reply <= 40; reply++) {
            memset(out,0x55,sizeof(out));
            int ret = uke_cpucp_get(&ph,UKE_C1DCVS_ALGO,param,NULL,0,out,bytes);
            assert(ret == (reply == (unsigned)bytes ? 0 : -EPROTO));
            assert(out[0] == (ret ? 0x55555555 : 0));
        }
        fault = -ETIMEDOUT;
        assert(uke_cpucp_get(&ph,UKE_C1DCVS_ALGO,param,NULL,0,out,bytes)==fault);
        fault = 0;
    }
    cpus = 7; assert(!uke_c1dcvs_size(3) && !uke_c1dcvs_size(4));
    assert(allocated == freed && allocated == 252);
    assert(uke_rm_decode((u8 *)m,20,100,&end) && end == 101);
    assert(uke_rm_decode((u8 *)m,20,101,&end) && end == 0);
    assert(!uke_rm_decode((u8 *)m,19,100,&end));
    m[2] = 100 + UKE_RM_TICKS;
    assert(uke_rm_decode((u8 *)m,20,100,&end) && !end);
    m[1] = 2; assert(uke_rm_decode((u8 *)m,20,100,&end) && !end);
    m[1] = 3; assert(!uke_rm_decode((u8 *)m,20,100,&end));
    for (unsigned i=0, ns=100000; i<4; i++,ns*=10)
        assert(uke_rpc_bucket(ns-1)==i && uke_rpc_bucket(ns)==i+1);
    adsp(); sensors(); admissions();
    puts("Uke SCMI, DSPPM, QoS, FastRPC, one-shot SSC and WMI contracts passed");
}
C
} >"$work/check.c"
"${CC:-gcc}" -O2 -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-sign-compare -Wno-address-of-packed-member -fsanitize=undefined \
    -fno-sanitize-recover=all "$work/check.c" -o "$work/check"
"$work/check"
