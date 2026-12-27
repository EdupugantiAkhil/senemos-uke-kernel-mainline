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
cat >test.c <<'C'
#include <assert.h>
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
struct info { const struct a6xx_info *a6xx; };
struct adreno_gpu { const struct info *info; u32 chip_id; };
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
static void run(u32 id, unsigned idle, int exists, unsigned n) {
 _Alignas(uint64_t) unsigned char bytes[8192]={0};
 struct cpu_gpu_lock *l=(void *)bytes;
 const u32 p[]={60,61};
 const struct pipe_entry d[]={{70,BIT(PIPE_BR)|BIT(PIPE_BV)}};
 const struct adreno_reglist_list ifpc={a732_ifpc_reglist_regs,sizeof(a732_ifpc_reglist_regs)/4},pre={p,2};
 const struct adreno_reglist_pipe_list dyn={d,1};
 const struct a6xx_info hw={exists?&ifpc:NULL,&pre,&dyn};
 const struct info info={&hw};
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
 run(0x43030b00,0,1,0);
 run(0x43030b00,3,1,53);
 run(0x43030b00,3,0,0);
 run(1,0,1,53);
 run(1,0,0,0);
 puts("A732 IFPC restore, opt-out, empty list, other chips and pipe offsets passed");
}
C
"${CC:-gcc}" -std=gnu11 -O1 -Wall -Wextra -Werror -fno-strict-aliasing \
    -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie test.c -o test
./test
