#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -eu
export TMPDIR=$PWD
{
cat <<'PRE'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint64_t u64;
static u64 now_ns;
static u64 ktime_get_ns(void) { return now_ns; }
PRE
sed -n '/^struct uke_sot {/,/^struct ktz8866 {/{ /^struct ktz8866 {/!p; }' "$linux/drivers/video/backlight/ktz8866.c"
cat <<'PRE'
#include "ktz8866-uke-levels.h"
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(x[0]))
#define BIT(n) (1u<<(n))
#define guard(lock) (void)
#define lockdep_assert_held(x) ((void)0)
#define min(a,b) ((a)<(b)?(a):(b))
#define DIV_ROUND_UP(a,b) (((a)+(b)-1)/(b))
#define BL_EN_BIT BIT(6)
#define BL_CORE_SUSPENDED BIT(1)
#define MAX_BRIGHTNESS 2047
#define READ_ONCE(x) (x)
#define dev_err(...) ((void)0)
#define ktz8866_uke_note_light(x) ((void)0)
static int current=1,uke_panel_caller=0;
struct ktz8866_state {unsigned int enable,lsb,msb;};
struct ktz8866 {
 struct uke_sot sot;
 struct ktz8866 *peer;
 int lock;
 unsigned int requested,ceiling,applied;
 bool limited, cooling_blocked;
 unsigned int wake_ms,sleep_ms,last_wake_ms,last_sleep_ms,fade_errors,wakes,sleeps;
 struct ktz8866_state hw;
};
struct thermal_cooling_device {struct ktz8866 *devdata;};
struct backlight_device {struct ktz8866 *ktz; struct {unsigned int brightness,state;} props;};
static bool mock_blank;
#define bl_get_data(bd) ((bd)->ktz)
#define backlight_is_blank(bd) (mock_blank||((bd)->props.state & BL_CORE_SUSPENDED))
#define backlight_get_brightness(bd) (backlight_is_blank(bd)?0:(bd)->props.brightness)
static int notices,writes,reads,failwrite,failread,failcheck,checks;
#define sysfs_notify(a,b,c) do{assert(strcmp(c,"uke_thermal_state")==0);notices++;}while(0)
static int ktz8866_read_state(struct ktz8866 *k,struct ktz8866_state *s){
 if(++reads==failread)return -EIO;
 *s=k->hw;return 0;
}
static int ktz8866_write_state(struct ktz8866 *k,const struct ktz8866_state *s){
 k->hw=*s;return ++writes==failwrite?-EIO:0;
}
static bool ktz8866_state_equal(const struct ktz8866_state *a,const struct ktz8866_state *b){
 return !memcmp(a,b,sizeof(*a));
}
static int ktz8866_check_state(struct ktz8866 *k,const struct ktz8866_state *s){
 return ++checks==failcheck||!ktz8866_state_equal(&k->hw,s)?-EIO:0;
}
static int ktz8866_uke_fade(struct ktz8866 *k,struct ktz8866_state *old,struct ktz8866_state *next,bool lit){
 k->hw=next[0];k->peer->hw=next[1];return 0;
}
PRE
sed -n '/^#define UKE_BL_MAP_LAST/,/^}/p;/^static int ktz8866_uke_apply_locked/,/^static const struct thermal_cooling_device_ops/{ /^static const struct thermal_cooling_device_ops/!p; }' "$linux"/drivers/video/backlight/ktz8866.c
cat <<'POST'
int main(void)
{
 struct ktz8866 secondary={0},k={.peer=&secondary,.ceiling=2047};
 struct thermal_cooling_device cooler={&k};
 struct backlight_device bd={.ktz=&k};
 unsigned long max,state;
 assert(!ktz8866_uke_max_state(&cooler,&max)&&max==255);
 assert(ktz8866_uke_set_state(&cooler,max+1)==-EINVAL);
 assert(ktz8866_uke_set_state(&cooler,~0ul)==-EINVAL);
 #define request(v) do {bd.props.brightness=(v);assert(!ktz8866_uke_update_status(&bd));} while(0)
 #define set(v) do {assert(!ktz8866_uke_set_state(&cooler,(v))); assert(!ktz8866_uke_cur_state(&cooler,&state)&&state==(v));}while(0)
 #define pair() do {assert(ktz8866_state_equal(&k.hw,&secondary.hw));assert((k.hw.msb*8+(k.hw.lsb&7))==ktz8866_uke_code(k.applied));}while(0)
 request(1500);pair();assert(!k.limited&&notices==0);
 assert(k.sot.lit && uke_sot_read(&k.sot,0)==0);
 now_ns=600001; request(400); now_ns=86400000000000ULL;
 assert(uke_sot_read(&k.sot,now_ns)==now_ns);
 mock_blank=true; request(0); assert(!k.sot.lit);
 now_ns+=123456789; assert(uke_sot_read(&k.sot,now_ns)==86400000000000ULL);
 mock_blank=false; request(1500); now_ns+=999999;
 assert(uke_sot_read(&k.sot,now_ns)==86400000999999ULL);
 int prev=reads;
 set(1);assert(!k.limited&&notices==0&&reads==prev);
 set(100);assert(k.limited&&notices==1&&k.ceiling==1247&&k.applied==1247);
 assert(k.requested==1500&&bd.props.brightness==1500);pair();
 set(100);set(125);assert(k.limited&&notices==1);
 request(1700);assert(k.requested==1700&&k.applied==1047&&notices==1);pair();
 set(0);assert(k.applied==1700&&!k.limited&&notices==2);pair();
 set(255);assert(k.applied==7&&k.limited&&notices==3);pair();
 mock_blank=true;uke_panel_caller=1;request(1700);assert(k.applied==0&&k.limited&&notices==3);pair();
 prev=reads;set(230);set(0);assert(!k.limited&&notices==4&&k.applied==0);
 set(100);assert(reads==prev&&notices==4&&!k.limited);
 mock_blank=false;request(1700);pair();assert(notices==5&&k.limited&&k.applied==1247&&k.wakes==1);
 uke_panel_caller=0;request(700);pair();assert(notices==6&&!k.limited&&k.applied==700);
 bd.props.state=BL_CORE_SUSPENDED;request(700);prev=reads;set(255);set(0);
 assert(reads==prev&&notices==6&&k.applied==0);bd.props.state=0;request(700);pair();
 for(int i=1;i<=2;i++){
  failread=reads+i;assert(ktz8866_uke_set_state(&cooler,255)==-EIO);pair();
  failwrite=writes+i;assert(ktz8866_uke_set_state(&cooler,255)==-EIO);pair();
  failcheck=checks+i;assert(ktz8866_uke_set_state(&cooler,255)==-EIO);pair();
  assert(k.ceiling==2047&&!k.limited&&notices==6&&k.applied==700);
 }
 for(int i=0;i<=255;i++){
  set(i);
  for(int j=0;j<=2047;j++){
   int r=j<2?2:j;
   int before=notices;bool old=k.limited;
   request(j);pair();
   assert(bd.props.brightness==r&&k.requested==r);
   assert(k.ceiling==2047-i*8&&k.applied==min(k.ceiling,k.requested));
   assert(k.limited==(r>k.ceiling));
   assert(notices==before+(old!=k.limited));
  }
 }
 set(0);pair();assert(k.applied==2047&&k.requested==2047);
 printf("KTZ8866 paired mock: 524288 request/state combinations, 6 fault injections, blank/suspend/fade, release, notification edges passed\n");
 return 0;
}
POST
}>test-thermal.c
gcc -g -Wall -Werror -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -I"$linux"/drivers/video/backlight test-thermal.c -o test-thermal.bin
./test-thermal.bin
