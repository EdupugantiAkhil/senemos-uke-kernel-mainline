#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
p=$(realpath -e "$1/drivers/net/wireless/ath/ath11k")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
cat > policy.c <<'C'
#include <stdbool.h>
#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define READ_ONCE(x) (x)
#define timer_container_of(ab,pt,field) ((struct ath11k_base *)((char *)(pt) - offsetof(struct ath11k_base, field)))
#define msecs_to_jiffies(x) (((x)+3)/4)
#define jiffies 100UL
typedef unsigned char u8;
enum uke_power_mode { UKE_BALANCED, UKE_SAVER, UKE_PERFORMANCE };
static enum uke_power_mode mode;
#define UKE_M_QUIET 256
#define UKE_M_WIFI 16
static int quiet, transitions;
static int uke_mobile_flags(void){return quiet ? UKE_M_QUIET : 0;}
static void uke_mobile_event(int e, bool v){assert(e==UKE_M_WIFI && v);transitions++;}
static enum uke_power_mode qcom_uke_power_mode(void) { return mode; }
enum { NL80211_IFTYPE_STATION=1, IEEE80211_IFACE_ITER_NORMAL=0 };
struct ieee80211_vif {
    int type;
    bool p2p;
    struct { bool assoc, ps; } cfg;
};
struct hw { int count; struct ieee80211_vif vif; };
static void ieee80211_iterate_active_interfaces_atomic(struct hw *hw, int flags,
        void (*fn)(void *, u8 *, struct ieee80211_vif *), void *data)
{
    assert(flags == IEEE80211_IFACE_ITER_NORMAL);
    for (int i = 0; i < hw->count; ++i) fn(data, NULL, &hw->vif);
}
struct timer_list { unsigned long when; };
struct ath11k { struct hw *hw; unsigned long monitor_flags; struct {unsigned pktlog_mode, extd_rx_stats;} debug; };
struct ath11k_base { struct ath11k ar; struct timer_list mon_reap_timer; bool uke_mon_backoff_capable; uint8_t uke_mon_empty_polls; struct {int num_rxdma_per_pdev;} hw_params; };
static struct ath11k *ath11k_ab_to_ar(struct ath11k_base *ab,int i){assert(i==0);return &ab->ar;}
static int work[2],calls;
static int ath11k_dp_rx_process_mon_rings(struct ath11k_base *ab,int i,void *napi,int budget){assert(!napi && i==calls++ && i<ab->hw_params.num_rxdma_per_pdev && budget==128);return work[i];}
static void mod_timer(struct timer_list *t,unsigned long next){t->when=next;}
static void timer_reduce(struct timer_list *t,unsigned long next){if(!t->when || next<t->when)t->when=next;}
C
grep '^#define ATH11K_MON_TIMER_INTERVAL ' "$p/core.h" >>policy.c
grep '^#define DP_MON_SERVICE_BUDGET ' "$p/dp.h" >>policy.c
sed -n '/^#define ATH11K_UKE_MON_EMPTY_POLLS/,/^static int ath11k_dp_purge_mon_ring/{ /^static int ath11k_dp_purge_mon_ring/!p; }' "$p/dp_rx.c" >>policy.c
cat >>policy.c <<'C'
int main(void){
 struct ath11k_base ab={0};
 unsigned total=0;
 struct hw hw={.count=1,.vif={.type=NL80211_IFTYPE_STATION,.cfg={.assoc=true,.ps=true}}};
 ab.ar.hw=&hw;
 assert(uke_mon_backoff);
 ab.uke_mon_backoff_capable=true;
 ab.hw_params.num_rxdma_per_pdev=1;
 for(int m=0;m<64;m++){
  hw.count=m&3;
  hw.vif.type=!!(m&4);
  hw.vif.p2p=!!(m&8);
  hw.vif.cfg.assoc=!!(m&16);
  hw.vif.cfg.ps=!!(m&32);
  ab.uke_mon_empty_polls=0;
  for(int j=0;j<32;j++) {
   calls=0;
   ab.mon_reap_timer.when=0;
   ath11k_dp_service_mon_ring(&ab.mon_reap_timer);
   assert(ab.mon_reap_timer.when==((m==53 && j>=7)?105:103));
  }
 }
 hw.count=1;
 hw.vif.type=NL80211_IFTYPE_STATION;
 hw.vif.p2p=false;
 hw.vif.cfg.assoc=hw.vif.cfg.ps=true;
 puts("PASS 64 interface combinations including AP, concurrent, P2P and PS off");
 for(quiet=0; quiet<=1; quiet++)
 for(mode=UKE_BALANCED; mode<=UKE_PERFORMANCE; mode++)
 for(int m=0;m<128;m++){
  ab.uke_mon_backoff_capable=!!(m&1);
  ab.hw_params.num_rxdma_per_pdev=(m&1)?1:2;
  uke_mon_backoff=!!(m&2);
  ab.ar.monitor_flags=(m&4)?2:0;
  ab.ar.debug.pktlog_mode=!!(m&8);
  ab.ar.debug.extd_rx_stats=!!(m&16);
  int eligible=(m&7)==3 && mode!=UKE_PERFORMANCE;
#ifdef CONFIG_ATH11K_DEBUGFS
  eligible=eligible&&!(m&24);
#endif
  ab.uke_mon_empty_polls=0;
  int empty=0;
  for(int j=0;j<1200;j++){
   calls=0;
   work[0]=j%512==103?128:j%512==201?-1:j%512==403?1:0;
   work[1]=1;
   int sooner=(m&32)&&j%10==0;
   ab.mon_reap_timer.when=sooner?103:0;
   if((m&64)&&j==601)uke_mon_backoff=false;
   if((m&64)&&j==602)uke_mon_backoff=!!(m&2);
   empty=(eligible&&uke_mon_backoff&&!work[0])?empty+1:0;
   ath11k_dp_service_mon_ring(&ab.mon_reap_timer);
   assert(calls==ab.hw_params.num_rxdma_per_pdev);
   assert(ab.mon_reap_timer.when==((empty>=((mode==UKE_SAVER||quiet)?4:8)&&!sooner)?105:103));
   assert(ab.uke_mon_empty_polls==(empty>8?8:empty));
   total++;
  }
 }
 assert(transitions > 0);
 printf("PASS %u timer callbacks\n",total);
}
C
for cc in gcc clang;do
 for dbg in -UCONFIG_ATH11K_DEBUGFS -DCONFIG_ATH11K_DEBUGFS;do
  echo "$cc $dbg"
  "$cc" -std=c11 -O2 -Wall -Werror -Wextra -Wno-unused-parameter -fsanitize=undefined -fno-sanitize-recover=all "$dbg" -c policy.c -o policy.o
  gcc -fsanitize=undefined policy.o -o policy
  ./policy
 done
done
