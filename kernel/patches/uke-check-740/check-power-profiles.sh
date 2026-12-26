#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Compile the exact policy functions with finite synthetic device tables.
set -euo pipefail
ulimit -c 0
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
static int qcom_uke_power_mode(void) { return mode; }
C
sed -n '/^enum uke_power_mode {/,/^};/p' "$src/include/linux/soc/qcom/uke-platform-profile.h" >>test.c
extract "$profile" uke_saver_limit
extract "$qcom/uke-memlat.c" uke_map_vote
extract "$src/drivers/net/wireless/ath/ath11k/mac.c" ath11k_uke_ps_timeout
cat >>test.c <<'C'
#define SD_ASYM_CPUCAPACITY 1
#define SCHED_NORMAL 0
struct task_struct { int mm, policy, nice, cpus_ptr; };
struct sched_domain { int flags, mask; };
static int active, idle, fits;
static unsigned long capacity[] = {300, 650, 650, 1024}, actual[4];
#define arch_scale_cpu_capacity(cpu) capacity[cpu]
#define get_actual_cpu_capacity(cpu) actual[cpu]
#define task_nice(p) ((p)->nice)
#define sched_domain_span(sd) ((sd)->mask)
#define for_each_cpu_and(cpu,d,a) for(cpu=0;cpu<4;cpu++) if ((d)&(a)&(1<<cpu))
#define cpu_active(cpu) (active&(1<<cpu))
#define available_idle_cpu(cpu) (idle&(1<<cpu))
#define task_fits_cpu(p,cpu) (fits&(1<<cpu))
#define max(x,y) ((x)>(y)?(x):(y))
#define map_util_perf(x) ((x)+((x)>>2))
C
extract "$src/kernel/sched/fair.c" uke_exec_cpu
sed -n '/^unsigned long sugov_effective_cpu_perf(/,/^}/p' "$src/kernel/sched/cpufreq_schedutil.c" >>test.c
cat >>test.c <<'C'
static void test_scheduler(void)
{
    struct task_struct task={1,0,0,15};
    struct sched_domain domain={1,15};
    for(int i=0;i<4;i++) actual[i]=capacity[i];
    for (int m=0;m<=2;m++) {
        mode=m;
        assert(!sugov_effective_cpu_perf(0,0,0,1024));
        assert(sugov_effective_cpu_perf(0,0,100,1024)==100);
        assert(sugov_effective_cpu_perf(0,1024,0,500)==500);
        assert(sugov_effective_cpu_perf(0,400,0,1024)==
               (m==UKE_BALANCED ? 500 : m==UKE_SAVER ? 450 : 600));
        for(int mask=0;mask<16;mask++) for(idle=0;idle<16;idle++)
        for(active=0;active<16;active++) for(fits=0;fits<16;fits++) {
            task.cpus_ptr=mask|2;
            int allowed=task.cpus_ptr & idle & active & fits;
            int dest=uke_exec_cpu(&task,&domain,1);
            int expected=m==UKE_SAVER && (allowed&1) ? 0 :
                         m==UKE_PERFORMANCE && (allowed&8) ? 3 : 1;
            assert(dest==expected);
        }
    }
    active=idle=fits=task.cpus_ptr=15;
    actual[3]=100;
    mode=UKE_PERFORMANCE;
    assert(uke_exec_cpu(&task,&domain,1)==1);
    mode=UKE_SAVER;
    assert(uke_exec_cpu(&task,&domain,1)==0);
    domain.mask=14;
    assert(uke_exec_cpu(&task,&domain,1)==1);
    domain.mask=15;
    task.nice=5;
    assert(uke_exec_cpu(&task,&domain,1)==1);
    puts("PASS launch placement, thermal pressure, domain, idle, fit and utilization bounds");
}
C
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
    test_scheduler();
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
# Replay the simple_ondemand and BWMON paths with synthetic OPPs.
cat >flow.c <<'C'
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdbool.h>
typedef int irqreturn_t;
#define BIT(n) (1u<<(n))
#define BWMON_IRQ_ENABLE_MASK (BIT(1)|BIT(3))
#define IRQ_HANDLED 1
#define IS_ERR(p) (!(p))
#define PTR_ERR(p) (-ERANGE)
#define min(x,y) ((x)<(y)?(x):(y))
#define dev_err_ratelimited(...) ((void)0)
#define trace_qcom_bwmon_update(...) ((void)0)
#define bwmon_clear_counters(...) ((void)0)
#define bwmon_clear_irq(...) ((void)0)
#define bwmon_enable(b,m) ((b)->enabled=(m))
#define bwmon_set_threshold(b,k,v) ((b)->threshold[k]=(v))
enum {F_THRESHOLD_HIGH,F_THRESHOLD_MED};
struct icc_bwmon {
    unsigned int target_kbps, current_kbps, min_bw_kbps, max_bw_kbps, enabled;
    int retry_opp, regs[2];
    unsigned threshold[2];
    void *dev;
};
struct dev_pm_opp { unsigned rate; int refs; };
static struct dev_pm_opp levels[]={{100},{200},{400},{800}};
static int refuse;
static struct dev_pm_opp *pick(unsigned *rate, int step) {
    for(int i=(step==1?0:3);i>=0 && i<4;i+=step) {
        if(step==1 ? levels[i].rate>=*rate : levels[i].rate<=*rate) {
            levels[i].refs++;
            *rate=levels[i].rate;
            return &levels[i];
        }
    }
    return NULL;
}
#define dev_pm_opp_find_bw_ceil(d,x,i) pick(x,1)
#define dev_pm_opp_find_bw_floor(d,x,i) pick(x,-1)
static void dev_pm_opp_put(struct dev_pm_opp *o) {assert(o && --o->refs>=0);}
#define dev_pm_opp_set_opp(d,o) (assert((o)->refs>0),refuse)
static int mode;
static int qcom_uke_power_mode(void) {return mode;}
struct devfreq_simple_ondemand_data {unsigned upthreshold, downdifferential;};
struct devfreq_dev_status {unsigned long total_time, busy_time, current_frequency;};
struct devfreq {struct devfreq_dev_status last_status; struct devfreq_simple_ondemand_data *data;};
#define DEVFREQ_MAX_FREQ ULONG_MAX
#define devfreq_update_stats(df) 0
#define div_u64(x,y) ((x)/(y))
C
sed -n '/^enum uke_power_mode {/,/^};/p' "$src/include/linux/soc/qcom/uke-platform-profile.h" >>flow.c
sed -n '/^static irqreturn_t bwmon_intr_thread(/,/^}/p' "$qcom/icc-bwmon.c" >>flow.c
sed -n '/^#define DFSO_UPTHRESHOLD/,/^}/p' "$src/drivers/devfreq/governor_simpleondemand.c" >>flow.c
cat >>flow.c <<'C'
static void storage(struct devfreq_simple_ondemand_data *data)
{
C
sed -n '/struct devfreq_simple_ondemand_data \*data = &hba->vps->ondemand_data;/,/data->downdifferential = mode/{ /struct devfreq_simple_ondemand_data/d;p; }' "$src/drivers/ufs/core/ufshcd.c" >>flow.c
cat >>flow.c <<'C'
}
struct gpu_priv {struct devfreq_simple_ondemand_data gpu_devfreq_config;};
static void gpu(struct gpu_priv *priv)
{
C
sed -n '/priv->gpu_devfreq_config.upthreshold =$/,+1p' "$src/drivers/gpu/drm/msm/msm_gpu_devfreq.c" >>flow.c
cat >>flow.c <<'C'
}
int main(void)
{
    struct icc_bwmon b={.regs={0,1},.min_bw_kbps=100,.max_bw_kbps=800};
    for (mode=0; mode<3; mode++) {
        struct gpu_priv priv={{0,10}};
        struct devfreq_simple_ondemand_data d={0};
        storage(&d);
        gpu(&priv);
        for(int k=0;k<2;k++) {
            struct devfreq f={{100,0,100000}, k ? &d : &priv.gpu_devfreq_config};
            int threshold=k ? (mode==UKE_SAVER?80:mode==UKE_PERFORMANCE?55:70)
                            : (mode==UKE_PERFORMANCE?40:50);
            for(int busy=0;busy<=100;busy++) {
                unsigned long freq;
                f.last_status.busy_time=busy;
                assert(!devfreq_simple_ondemand_func(&f,&freq));
                assert((freq==ULONG_MAX)==(busy>threshold));
                if(!busy) assert(!freq);
            }
        }
        for(unsigned measured=0; measured<1000; measured++) {
            unsigned band=measured<=100?100:measured<=200?200:measured<=400?400:800;
            unsigned request=(mode==UKE_PERFORMANCE && band>100 && band<800)?band*2:band;
            b.target_kbps=measured;
            assert(bwmon_intr_thread(0,&b)==IRQ_HANDLED);
            assert(b.current_kbps==request);
            assert(b.threshold[0]==band+1);
            if (b.enabled&BIT(1)) assert(b.threshold[1]<measured);
            for(int j=0;j<4;j++)assert(!levels[j].refs);
        }
        refuse=-EIO;b.target_kbps=0;
        bwmon_intr_thread(0,&b);
        assert(b.current_kbps==800 && b.retry_opp);
        refuse=0;b.target_kbps=0;
        bwmon_intr_thread(0,&b);
        assert(b.current_kbps==100 && !b.retry_opp);
    }
    puts("PASS GPU and UFS load thresholds, BWMON bands, IRQ hysteresis, retry and OPP lifetimes");
}
C
for cc in gcc clang; do
    "$cc" -std=gnu11 -O2 -Wall -Werror -fsanitize=undefined -fno-sanitize-recover=all -c flow.c
    gcc -fsanitize=undefined flow.o -o flow
    ./flow
done
