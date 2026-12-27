#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the driver code without probing MMIO, a GMU or a receiver.
set -euo pipefail
msm=$(realpath -e "$1")/drivers/gpu/drm/msm
dpu=$msm/disp/dpu1
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint8_t u8;
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define sysfs_emit(buf,...) snprintf(buf,4096,__VA_ARGS__)
struct kernel_param {void *arg;};
static int kstrtobool(const char *s,bool *out) {
 if (!strcmp(s,"0")) *out=false;
 else if (!strcmp(s,"1")) *out=true;
 else return -EINVAL;
 return 0;
}
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*(a)))
static bool fitted;
#define of_machine_is_compatible(x) (fitted && !strcmp(x,"xiaomi,uke"))
C
sed -n '/^struct msm_uke_option {/,/^};/p; /^static int msm_uke_set(/,/^}/p; /^static int msm_uke_get(/,/^}/p; /^bool a732_ifpc_trial;/,/^};/p' "$msm/msm_drv.c"
echo 'static void resolve(void) {'
sed -n '/^static int __init msm_drm_register(void)/,/^\s*if (!modeset)/{ /unsigned int i;/,/^\s*}/p; }' "$msm/msm_drv.c"
echo '}'
sed -n '/^static inline u32 dpu_wb_dnsc_ratio(/,/^}/p' "$dpu/dpu_hw_wb.h"
cat <<'C'
#define DP_DSC_RECEIVER_CAP_SIZE 16
struct drm_display_mode {unsigned int dummy;};
struct msm_dp_dsc_config {unsigned int picked;};
static bool dp_dsc10_trial;
static int maximum;
static int pick(int bpp,struct msm_dp_dsc_config *c) {
 if (bpp>maximum) return -ENOSPC;
 c->picked=bpp;return 0;
}
#define dp_dsc_prepare_rgb(caps,fec,mode,bpc,bpp,rate,lanes,result) pick(bpp,result)
#define msm_dp_dsc_prepare(caps,fec,mode,bpc,rate,lanes,result) pick(8,result)
C
sed -n '/^int msm_dp_dsc_prepare_sst(/,/^}/p' "$msm/dp/dp_dsc.c"
cat <<'C'
#define GMU_IDLE_STATE_IFPC 3
#define HFI_FEATURE_IFPC 1
struct a6xx_gmu { int idle_level; };
static unsigned sent;
static int a6xx_hfi_feature_ctrl_msg(struct a6xx_gmu *g,int key,int enable,int hyst) {
 assert(g->idle_level==3 && key==HFI_FEATURE_IFPC && enable==1 && hyst==IFPC_LONG_HYST);
 sent++;return -EIO;
}
C
sed -n '/^#define IFPC_LONG_HYST/p' "$msm/adreno/a6xx_hfi.c" >"$work/hyst"
sed -n '/^static int a6xx_hfi_enable_ifpc(/,/^}/p' "$msm/adreno/a6xx_hfi.c"
cat <<'C'
int main(void) {
 char buf[4096];
 struct kernel_param option={&msm_uke_defaults[0]};
 resolve(); for(unsigned i=0;i<ARRAY_SIZE(msm_uke_defaults);i++)assert(!*msm_uke_defaults[i].enabled);
 fitted=true;resolve();
 assert(!a732_ifpc_trial && cliffs_wb_dnsc && o82_hdr10_trial && o82_live_render_size && dp_dsc_adaptive_bpp && dp_mst_dsc_adaptive_bpp);
 struct kernel_param wb={&msm_uke_defaults[1]};
 assert(!msm_uke_set("0",&wb));resolve();assert(!cliffs_wb_dnsc);
 assert(!msm_uke_set("1",&wb));
 assert(!msm_uke_set("0",&option));resolve();
 assert(!a732_ifpc_trial && cliffs_wb_dnsc && o82_hdr10_trial && o82_live_render_size && dp_dsc_adaptive_bpp && dp_mst_dsc_adaptive_bpp);
 assert(msm_uke_set("bad",&option)==-EINVAL && !a732_ifpc_trial);
 assert(!msm_uke_set(NULL,&option) && a732_ifpc_trial);
 assert(msm_uke_get(buf,&option)==2 && !strcmp(buf,"Y\n"));
 struct a6xx_gmu g={0};
 assert(!a6xx_hfi_enable_ifpc(&g)&&!sent);
 g.idle_level=3;assert(a6xx_hfi_enable_ifpc(&g)==-EIO&&sent==1);
 struct msm_dp_dsc_config d={0};
 for(int b=8;b<=10;b+=2)for(maximum=7;maximum<=15;maximum++){
  int rc=msm_dp_dsc_prepare_sst(NULL,1,NULL,b,810000,2,&d);
  if(maximum<8){assert(rc==-ENOSPC);continue;}
  assert(!rc && d.picked==(b==8?(maximum>=12?12:8):(maximum>=15?15:maximum>=10?10:8)));
 }
 dp_dsc_adaptive_bpp=false;assert(!msm_dp_dsc_prepare_sst(NULL,1,NULL,10,810000,2,&d)&&d.picked==8);
 for(unsigned n=2;n<=8;n++) {
  assert(dpu_wb_dnsc_ratio(400*n,268*n,400,268)==n);
  assert(!dpu_wb_dnsc_ratio(400*n,268*n,399,268));
 }
 assert(!dpu_wb_dnsc_ratio(0,0,0,0));
 assert(!dpu_wb_dnsc_ratio(3200,2136,3200,2136));
 assert(!dpu_wb_dnsc_ratio(3200,2136,1600,534));
 assert(!dpu_wb_dnsc_ratio(3200,2136,200,133));
 assert(!dpu_wb_dnsc_ratio(9000,8000,900,800));
 assert(!dpu_wb_dnsc_ratio(3600,1800,400,200));
 assert(dpu_wb_dnsc_ratio(3200,2136,400,267)==8);
 assert(dpu_wb_dnsc_ratio(3840,2160,1280,720)==3);
 puts("PASS Uke defaults and overrides, HFI error propagation, DSC selection and integral WB2");
}
C
} >"$work/check.c"
"${CC:-cc}" -std=gnu11 -Wall -Werror -fsanitize=undefined -fno-sanitize-recover=all -include "$work/hyst" "$work/check.c" -o "$work/check"
"$work/check"
