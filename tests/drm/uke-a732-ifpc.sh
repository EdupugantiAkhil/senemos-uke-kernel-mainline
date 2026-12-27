#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the actual power-up buffer builder with mock register reads.
set -euo pipefail
gpu=$(realpath -e "$1")/drivers/gpu/drm/msm/adreno
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
sed -n '/ADRENO_CHIP_IDS(0x43030b00)/,/preempt_record_size/p' "$gpu/a7xx_catalog.c" |
    grep -F '.ifpc_reglist = &a732_ifpc_reglist,'
sed -n '/^struct cpu_gpu_lock {/,/^};/p' "$gpu/a6xx_gpu.h" >lock.inc
sed -n '/^static const u32 a732_ifpc_reglist_regs\[\]/,/^};/p' "$gpu/a7xx_catalog.c" >list.inc
sed -n '/^static void a7xx_patch_pwrup_reglist(/,/^}/p' "$gpu/a6xx_gpu.c" >builder.inc
grep -Fq 'gmu->idle_level = a6xx_gmu_use_ifpc(adreno_gpu) ?' "$gpu/a6xx_gmu.c"
sed -n '/^#define A732_IFPC_REG_COUNT /p' "$gpu/a6xx_gpu.h" >selection.inc
sed -n '/^static bool a6xx_gmu_use_ifpc(/,/^}/p' "$gpu/a6xx_gmu.c" >>selection.inc
cat >test.c <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
#define BIT(i) (1u << (i))
#define REG_A6XX_TPL1_NC_MODE_CNTL 1
#define REG_A6XX_SP_NC_MODE_CNTL 2
#define REG_A6XX_CP_DBG_ECO_CNTL 3
#define REG_A6XX_CP_PROTECT_CNTL 4
#define REG_A6XX_CP_PROTECT(i) (5+(i))
#define REG_A6XX_CP_AHB_CNTL 53
#define REG_A7XX_CP_APERTURE_CNTL_HOST 200
#define A7XX_CP_APERTURE_CNTL_HOST_PIPE(i) (i)
#define GMU_IDLE_STATE_IFPC 3
enum { PIPE_NONE, PIPE_BR, PIPE_BV };
#include "lock.inc"
#include "list.inc"
struct adreno_reglist_list {const u32 *regs; int count;};
struct pipe_entry {u32 offset,pipe;};
struct adreno_reglist_pipe_list {const struct pipe_entry *regs; int count;};
struct a6xx_info {
 const struct adreno_reglist_list *ifpc_reglist,*pwrup_reglist;
 const struct adreno_reglist_pipe_list *dyn_pwrup_reglist;
};
struct info { const struct a6xx_info *a6xx; unsigned quirks; };
struct adreno_gpu { const struct info *info; u32 chip_id; };
#define ADRENO_QUIRK_IFPC BIT(4)
static bool fitted, a732_ifpc_trial;
#define of_machine_is_compatible(s) (fitted && !strcmp(s,"xiaomi,uke"))
#include "selection.inc"
struct a6xx_gpu {
 void *pwrup_reglist_ptr;
 struct { unsigned idle_level; } gmu;
 unsigned dynamic_sel_reglist_offset;
};
struct msm_gpu {struct adreno_gpu adreno; struct a6xx_gpu hw; unsigned pipe;};
#define to_adreno_gpu(g) (&(g)->adreno)
#define to_a6xx_gpu(g) (&((struct msm_gpu *)(g))->hw)
static u32 gpu_read(struct msm_gpu *gpu,u32 r) {return 0x10200 + r + gpu->pipe * 256;}
static void gpu_write(struct msm_gpu *gpu,u32 r,u32 val) {
 assert(r==REG_A7XX_CP_APERTURE_CNTL_HOST);gpu->pipe=val;
}
#include "builder.inc"
static void selection(void) {
 u32 regs[53];
 assert(sizeof regs == sizeof a732_ifpc_reglist_regs);
 memcpy(regs,a732_ifpc_reglist_regs,sizeof regs);
 struct adreno_reglist_list list={regs,53};
 struct a6xx_info hw={.ifpc_reglist=&list};
 struct info info={.a6xx=&hw};
 struct adreno_gpu gpu={&info,0x43030b00};
 for(unsigned i=0;i<8;i++){
  fitted=i&1;
  a732_ifpc_trial=i&2;
  info.quirks=(i&4)?ADRENO_QUIRK_IFPC:0;
  gpu.chip_id=0x43030b00;
  assert(a6xx_gmu_use_ifpc(&gpu)==(fitted && a732_ifpc_trial));
  gpu.chip_id=1;
  assert(a6xx_gmu_use_ifpc(&gpu)==!!info.quirks);
 }
 gpu.chip_id=0x43030b00;
 for(int n=0;n<=54;n++){
  list.count=n;
  assert(a6xx_gmu_use_ifpc(&gpu)==(n==53));
 }
 list.count=53;
 for(unsigned i=0;i<2;i++){
  regs[i]=0;
  assert(!a6xx_gmu_use_ifpc(&gpu));
  regs[i]=a732_ifpc_reglist_regs[i];
 }
 list.regs=NULL;
 assert(!a6xx_gmu_use_ifpc(&gpu));
 hw.ifpc_reglist=NULL;
 assert(!a6xx_gmu_use_ifpc(&gpu));
}
static void run(u32 id, unsigned idle, int exists, unsigned n) {
 _Alignas(uint64_t) unsigned char bytes[8192]={0};
 struct cpu_gpu_lock *l=(void *)bytes;
 const u32 p[]={60,61};
 const struct pipe_entry d[]={{70,BIT(PIPE_BR)|BIT(PIPE_BV)}};
 const struct adreno_reglist_list ifpc={a732_ifpc_reglist_regs,sizeof(a732_ifpc_reglist_regs)/4},pre={p,2};
 const struct adreno_reglist_pipe_list dyn={d,1};
 const struct a6xx_info hw={exists?&ifpc:NULL,&pre,&dyn};
 const struct info info={.a6xx=&hw};
 struct msm_gpu gpu={.adreno={&info,id},.hw={bytes,{idle},0}};
 u32 *out=(void *)l->regs;
 assert(ifpc.count==53);
 a7xx_patch_pwrup_reglist(&gpu);
 assert(l->ifpc_list_len==n && l->preemption_list_len==2 && l->dynamic_list_len==2);
 for(unsigned i=1;i<=n;i++){
  assert(*out++==i);assert(*out++==gpu_read(&gpu,i));
 }
 for(unsigned i=60;i<62;i++){assert(*out++==i);assert(*out++==gpu_read(&gpu,i));}
 for(unsigned i=PIPE_BR;i<=PIPE_BV;i++){
  assert(*out++==i);assert(*out++==70);assert(*out++==0x10200+70+i*256);
 }
 assert(!*out && !gpu.pipe && gpu.hw.dynamic_sel_reglist_offset==2);
}
int main(void) {
 selection();
 run(0x43030b00,0,1,0);
 run(0x43030b00,3,1,53);
 run(0x43030b00,3,0,0);
 run(1,0,1,53);
 run(1,0,0,0);
 puts("A732 IFPC selection, addressing, restore, opt-out, other chips and pipe offsets passed");
}
C
"${CC:-gcc}" -std=gnu11 -O1 -Wall -Wextra -Werror -fno-strict-aliasing \
    -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie test.c -o test
./test

# Run the GMU suspend wait and Linux polling loop with a virtual clock.
sed -n '/^static bool a6xx_gmu_check_idle_level(/,/^}/p; /^int a6xx_gmu_wait_for_idle(/,/^}/p' \
    "$gpu/a6xx_gmu.c" >wait.inc
sed -n '/^#define poll_timeout_us(/,/^})/p; /^#define read_poll_timeout(/,+2p' \
    "$gpu/../../../../../include/linux/iopoll.h" >poll.inc
cat >wait.c <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
typedef uint32_t u32;
typedef uint64_t u64, ktime_t;
enum { GMU_IDLE_STATE_ACTIVE=0, GMU_IDLE_STATE_SPTP=2, GMU_IDLE_STATE_IFPC=3 };
struct adreno_gpu;
struct ops {bool (*gx_is_on)(struct adreno_gpu *);};
struct adreno_gpu {u32 chip_id; struct ops *funcs; struct {bool needs_hw_init;} base;};
struct a6xx_gmu {int idle_level;};
struct a6xx_gpu {struct a6xx_gmu gmu; struct adreno_gpu base;};
#define container_of(ptr,type,member) ((type *)(ptr))
#define adreno_is_a8xx(a) false
#define REG_A8XX_GPU_GMU_CX_GMU_RPMH_POWER_STATE 8
#define REG_A6XX_GPU_GMU_CX_GMU_RPMH_POWER_STATE 6
static unsigned reads, sleeps, fallback, warnings, samples;
static int last;
static u64 now, ready;
static u32 gmu_read(struct a6xx_gmu *gmu,int reg) {
 assert(reg==6);reads++;
 if(gmu->idle_level==0)return 0;
 return now>=ready?3:0;
}
static bool powered;
static bool gx(struct adreno_gpu *gpu) {(void)gpu;return powered;}
#define ADRENO_IDLE_TIMEOUT 1000
#define jiffies_to_usecs(j) ((j)*1000)
#define ktime_get() now
#define ktime_add_us(t,v) ((t)+(v))
#define ktime_compare(t,v) (((t)>(v))-((t)<(v)))
#define might_sleep_if(x) assert(x)
#define barrier() ((void)0)
#define cpu_relax() ((void)0)
#define usleep_range(a,b) do { assert((a)>=10 && (b)<=100); sleeps++;now+=(b); } while(0)
#define spin_until(cond) (fallback++, (cond)?0:-ETIMEDOUT)
#define dev_warn_ratelimited(...) ((void)warnings++)
#define trace_msm_gmu_idle_wait(level,rc) do { samples++;last=(rc); } while(0)
#include "poll.inc"
#include "wait.inc"
static void check(u32 id,int level,u64 delay,bool on,int result,unsigned slow) {
 struct ops ops={gx};
 struct a6xx_gpu gpu={.gmu={level},.base={.chip_id=id,.funcs=&ops}};
 reads=sleeps=fallback=warnings=samples=now=0;powered=on;ready=delay;
 assert(a6xx_gmu_wait_for_idle(&gpu.gmu)==result);
 assert(samples==1 && last==result && fallback==slow);
 assert(warnings==(unsigned)(!slow && result==-ETIMEDOUT));
 assert(reads==sleeps+1);
 if(!slow && result)assert(now>=1000000 && now<=1000100);
 else if(!slow)assert(now==delay);
}
int main(void){
 check(0x43030b00,3,0,false,0,0);
 check(0x43030b00,3,300,false,0,0);
 check(0x43030b00,3,1000100,false,0,0);
 check(0x43030b00,3,2000000,false,-ETIMEDOUT,0);
 check(0x43030b00,3,0,true,-ETIMEDOUT,0);
 check(0x43030b00,0,0,true,0,1);
 check(1,3,0,false,0,1);
 check(1,2,0,true,0,1);
 puts("PASS A732 paced wait, final poll, GX on, timeout, opt-out and unrelated GPUs");
}
C
"${CC:-gcc}" -std=gnu11 -O1 -Wall -Wextra -Werror -fno-strict-aliasing \
    -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie wait.c -o wait
./wait

# A timestamp may be the only operation between resume and autosuspend.
sed -n '/^static int a7xx_get_param(/,/^}/p' "$gpu/a6xx_gpu.c" >timestamp.inc
sed -n '/^const struct adreno_gpu_funcs a7xx_gpu_funcs = {/,/^};/p' "$gpu/a6xx_gpu.c" |
    grep -Fq '.get_param = a7xx_get_param,'
cat >timestamp.c <<'C'
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
typedef uint32_t u32;
typedef uint64_t u64;
enum { MSM_PARAM_TIMESTAMP = 5, GMU_IDLE_STATE_IFPC = 3 };
struct msm_context;
struct adreno_gpu { u32 chip_id; };
struct a6xx_gpu { struct { int idle_level; } gmu; };
struct dev { int dev; };
struct msm_gpu { int lock; struct dev *pdev; };
static struct adreno_gpu adreno;
static struct a6xx_gpu device;
#define to_adreno_gpu(g) (&adreno)
#define to_a6xx_gpu(g) (&device)
static int held, active, resumes, inits, fallback, reads, resume_error, init_error, cold;
static void mutex_lock(int *l) { assert(!held && !*l); held = *l = 1; }
static void mutex_unlock(int *l) { assert(held && *l && !active); held = *l = 0; }
static int pm_runtime_resume_and_get(int *d)
{
	assert(held && !active && d);
	resumes++;
	active = !resume_error;
	return resume_error;
}
static void pm_runtime_put_autosuspend(int *d)
{
	assert(held && active && d);
	active = 0;
}
static int msm_gpu_hw_init(struct msm_gpu *gpu)
{
	assert(gpu->lock && active);
	if (!cold)
		return 0;
	inits++;
	cold = !!init_error;
	return init_error;
}
static u64 a6xx_gmu_get_timestamp(struct msm_gpu *gpu)
{
	assert(gpu->lock && active && !cold);
	return 0x1234567800000000ULL + ++reads;
}
static int adreno_get_param(struct msm_gpu *gpu, struct msm_context *ctx,
			    u32 p, u64 *v, u32 *len)
{
	assert(gpu && !ctx && p && v && len && !held && !active);
	fallback++;
	return -EINVAL;
}
#include "timestamp.inc"
int main(void)
{
	struct dev d = {};
	struct msm_gpu g = { .pdev = &d };
	u32 len = 0;
	u64 value = 11;
#define QUERY(p) a7xx_get_param(&g, NULL, p, &value, &len)
	device.gmu.idle_level = GMU_IDLE_STATE_IFPC;
	assert(QUERY(MSM_PARAM_TIMESTAMP) == -EINVAL);
	adreno.chip_id = 0x43030b00;
	device.gmu.idle_level = 0;
	assert(QUERY(MSM_PARAM_TIMESTAMP) == -EINVAL);
	device.gmu.idle_level = GMU_IDLE_STATE_IFPC;
	assert(QUERY(1) == -EINVAL);
	len = 4;
	assert(QUERY(MSM_PARAM_TIMESTAMP) == -EINVAL);
	assert(fallback == 4 && !resumes);
	len = 0;
	cold = 1;
	resume_error = -EIO;
	assert(QUERY(MSM_PARAM_TIMESTAMP) == -EIO && !inits && !active && !held);
	resume_error = 0;
	init_error = -ETIMEDOUT;
	assert(QUERY(MSM_PARAM_TIMESTAMP) == -ETIMEDOUT && inits == 1);
	assert(!active && !held && value == 11 && !reads && cold);
	init_error = 0;
	for (int i = 0; i < 128; i++) {
		cold = 1;
		for (int j = 0; j < 16; j++) {
			assert(!QUERY(MSM_PARAM_TIMESTAMP));
			assert(value == 0x1234567800000000ULL + (u64)reads);
			assert(!active && !held && inits == i + 2);
		}
	}
	assert(reads == 2048 && resumes == reads + 2);
	puts("PASS A732 cold and warm timestamps, balanced PM, errors and fallback");
}
C
"${CC:-gcc}" -std=gnu11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=all -no-pie timestamp.c -o timestamp
./timestamp
