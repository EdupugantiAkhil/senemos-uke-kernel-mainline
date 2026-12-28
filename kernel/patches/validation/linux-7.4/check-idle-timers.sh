#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
linux=$(realpath -e "$1")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
# Extract both board selectors and verify the exact guard logic without devices.
cat >pm.c <<'C'
#include <assert.h>
#include <string.h>
#include <stdbool.h>
#include <stdio.h>
static bool uke, gpu_id, ufs_id, gmu;
static bool of_machine_is_compatible(const char *id) {assert(!strcmp(id,"xiaomi,uke"));return uke;}
static bool of_device_is_compatible(void *node,const char *id) {
 if(node) {assert(!strcmp(id,"qcom,adreno-43030b00"));return gpu_id;}
 assert(!strcmp(id,"qcom,ufshc"));return ufs_id;
}
static bool of_property_present(void *node,const char *name) {assert(node&&!strcmp(name,"qcom,gmu"));return gmu;}
enum {DEVFREQ_TIMER_DELAYED,DEVFREQ_TIMER_DEFERRABLE};
struct dev {void *of_node;};
struct profile {int timer, polling_ms;};
struct platform {struct dev dev;};
static int gpu_mode(void) {
 struct platform dev={{(void*)1}};
 struct {struct platform *pdev;} card={&dev},*gpu=&card;
 struct {struct profile profile;} freq={{DEVFREQ_TIMER_DELAYED,50}},*df=&freq;
C
sed -n '/Defer load sampling/,/df->profile.timer = DEVFREQ_TIMER_DEFERRABLE;/p' "$linux/drivers/gpu/drm/msm/msm_gpu_devfreq.c" >>pm.c
cat >>pm.c <<'C'
 return df->profile.timer;
}
static int ufs_mode(void) {
 struct dev dev={0};
 struct {struct dev *dev;} host={&dev},*hba=&host;
 struct profile perf={0},*p=&perf;
C
sed -n '/^	p->polling_ms = 60;/,/p->timer = DEVFREQ_TIMER_DELAYED;/p' "$linux/drivers/ufs/host/ufs-qcom.c" >>pm.c
cat >>pm.c <<'C'
 assert(p->polling_ms==60);
 return p->timer;
}
int main(void){
 for(int i=0;i<16;++i) {
  uke=i&1; gpu_id=i&2; ufs_id=i&4; gmu=i&8;
  assert(gpu_mode()==(uke&&gpu_id&&gmu));
  assert(ufs_mode()==(uke&&ufs_id));
 }
 puts("PASS 16 devfreq guard combinations");
}
C
gcc -O2 -Wall -Werror -fsanitize=undefined pm.c -o pm
./pm
