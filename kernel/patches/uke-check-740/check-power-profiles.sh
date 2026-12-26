#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Compile the exact policy functions with finite synthetic device tables.
set -euo pipefail
src=$(realpath -e "$1")
qcom=$src/drivers/soc/qcom
profile=$qcom/uke-platform-profile.c
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
extract() { sed -n "/^static .* $2(/,/^}/p" "$1" >> test.c; }
cat >test.c <<'C'
#include <assert.h>
#include <stdbool.h>
#include <limits.h>
#include <stdio.h>
#include <errno.h>
#include <stdint.h>
typedef int32_t s32;
typedef uint32_t u32;
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define EM_PERF_STATE_INEFFICIENT 1
#define FREQ_QOS_MAX_DEFAULT_VALUE INT_MAX
struct em_perf_state { unsigned long frequency, flags; };
struct em_perf_domain { int nr_perf_states; struct em_perf_state table[6]; };
struct cpufreq_frequency_table { unsigned int frequency; };
struct cpufreq_policy {
    int cpu;
    struct { unsigned int min_freq, max_freq; } cpuinfo;
    struct cpufreq_frequency_table *freq_table;
};
static struct em_perf_domain *model;
#define em_cpu_get(cpu) model
#define em_perf_state_from_pd(pd) ((pd)->table)
#define cpufreq_for_each_valid_entry(e,t) for ((e)=(t); (e)->frequency; (e)++)
struct uke_memlat_monitor { struct {u32 memory_khz;} map[6]; unsigned rows; };
struct ath11k { struct {struct { int dynamic_ps_timeout; } conf;} *hw; };
struct ath11k_vif {struct ath11k *ar; bool vif;};
#define ath11k_mac_uke_beacon_filter_station(ar,vif) (vif)
static int mode;
#define qcom_uke_power_mode() mode
C
sed -n '/^enum uke_power_mode {/,/^};/p' "$src/include/linux/soc/qcom/uke-platform-profile.h" >>test.c
extract "$profile" uke_saver_limit
extract "$qcom/uke-memlat.c" uke_map_vote
extract "$src/drivers/net/wireless/ath/ath11k/mac.c" ath11k_uke_ps_timeout
cat >>test.c <<'C'
#define UKE_POLICIES 3
#define dev_err(...) ((void)0)
struct freq_qos_request { int unused; };
struct uke_cpu_preference {
    struct freq_qos_request min_request, max_request;
    s32 min_value, max_value;
};
struct uke_profile {
    struct uke_cpu_preference cpu[3];
    s32 gpu_value;
    bool consistent;
};
static unsigned calls, fail, fail2;
static int inject(s32 *saved, s32 value) {
    calls++;
    if (calls == fail || calls == fail2) return -EINVAL;
    *saved = value;
    return 0;
}
static int uke_cpu_request(struct freq_qos_request *r, s32 *saved, s32 val) {
    (void)r;
    return inject(saved, val);
}
static int uke_gpu_request(struct uke_profile *p, s32 val) {
    return inject(&p->gpu_value, val);
}
C
sed -n '/^struct uke_profile_values {/,/^};/p' "$profile" >>test.c
extract "$profile" uke_cpu_limits
extract "$profile" uke_profile_transaction
cat >>test.c <<'C'
int main(void)
{
    struct cpufreq_frequency_table table[] = {{100},{900},{700},{800},{1000},{0}};
    struct cpufreq_policy p = {0, {100,1000}, table};
    assert(uke_saver_limit(&p) == 800);
    struct em_perf_domain d = {4, {{100,0},{700,0},{800,1},{1000,0}}};
    model = &d;
    assert(uke_saver_limit(&p) == 700);
    d.table[1].flags = 1;
    assert(uke_saver_limit(&p) == INT_MAX);
    struct uke_memlat_monitor m = {{{100},{200},{200},{300},{500}},5};
    for (int i=0; i<3; i++) assert(!uke_map_vote(&m,0,i));
    assert(uke_map_vote(&m,100,UKE_SAVER)==100);
    assert(uke_map_vote(&m,200,UKE_PERFORMANCE)==300);
    assert(uke_map_vote(&m,200,UKE_BALANCED)==200);
    assert(uke_map_vote(&m,500,UKE_SAVER)==300);
    assert(uke_map_vote(&m,500,UKE_PERFORMANCE)==500);
    struct ath11k ar;
    typeof(*ar.hw) hw = {{100}};
    ar.hw = &hw;
    struct ath11k_vif vif = {&ar,true};
    mode=UKE_PERFORMANCE; assert(ath11k_uke_ps_timeout(&vif)==200);
    mode=UKE_BALANCED; assert(ath11k_uke_ps_timeout(&vif)==100);
    mode=UKE_SAVER; assert(ath11k_uke_ps_timeout(&vif)==50);
    vif.vif=false; assert(ath11k_uke_ps_timeout(&vif)==100);
    vif.vif=true; hw.conf.dynamic_ps_timeout=0; assert(!ath11k_uke_ps_timeout(&vif));
    mode=UKE_PERFORMANCE; hw.conf.dynamic_ps_timeout=INT_MAX;
    assert(ath11k_uke_ps_timeout(&vif)==INT_MAX);
    const struct uke_profile_values next = {{0,0,0},{500,700,800},633000};
    for (fail = 0; fail <= 10; fail++) {
        struct uke_profile b = {.consistent = true, .gpu_value=950000};
        for (int j=0; j<3; j++) b.cpu[j].max_value=INT_MAX;
        calls=0;
        assert(uke_profile_transaction(&b,&next)==(fail ? -EINVAL : 0));
        assert(b.consistent && b.gpu_value==(fail ? 950000 : 633000));
        for (int j=0; j<3; j++) {
            assert(!b.cpu[j].min_value);
            assert(b.cpu[j].max_value==(fail ? INT_MAX : next.max[j]));
        }
    }
    struct uke_profile b = {.consistent = true};
    calls=0; fail=3; fail2=4;
    assert(uke_profile_transaction(&b,&next)==-EIO && !b.consistent);
    puts("PASS CPU tables, idle and bounded cache votes, WLAN overrides, QoS commit and rollback");
}
C
for cc in gcc clang; do
    "$cc" -std=gnu11 -O2 -Wall -Werror -fsanitize=undefined -fno-sanitize-recover=all -c test.c
    gcc -fsanitize=undefined test.o -o test
    ./test
done
