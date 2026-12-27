#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -Eeuo pipefail
[[ $# == 2 ]]
catalog=$1
driver=$2
scratch=$(mktemp -d)
trap 'rm -f -- "$scratch/fixture.c" "$scratch/check"; rmdir -- "$scratch"' EXIT

cat > "$scratch/fixture.c" <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define BIT(n) (1U << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define DRM_DEBUG_ATOMIC(...) ((void)0)
#define DPU_ERROR(...) ((void)0)
enum { DPU_VBIF_QOS_OTLIM = 1, DPU_VBIF_QOS_REMAP };
struct dpu_vbif_dynamic_ot_cfg { u64 pps; u32 ot_limit; };
struct dpu_vbif_dynamic_ot_tbl { unsigned count; const struct dpu_vbif_dynamic_ot_cfg *cfg; };
struct dpu_vbif_qos_tbl { unsigned npriority_lvl; const u32 *priority_lvl; };
struct dpu_vbif_cfg {
    u32 len, features, default_ot_rd_limit, default_ot_wr_limit;
    u32 xin_halt_timeout, xin_halt_ack_shift, qos_rp_remap_size;
    struct dpu_vbif_dynamic_ot_tbl dynamic_ot_rd_tbl, dynamic_ot_wr_tbl;
    struct dpu_vbif_qos_tbl qos_rt_tbl, qos_nrt_tbl;
    unsigned memtype_count;
    u32 memtype[16];
};
struct dpu_hw_vbif {
    const struct dpu_vbif_cfg *cap;
    struct { u32 (*get_limit_conf)(struct dpu_hw_vbif *, u32, bool); } ops;
};
struct dpu_vbif_set_ot_params {
    bool is_wfd, rd;
    u32 width, height, frame_rate, xin_id;
};
static const u32 sm8650_rt_pri_lvl[] = {4,4,5,5,5,5,5,6};
static const u32 sdm845_nrt_pri_lvl[] = {3,3,3,3,3,3,3,3};
C
sed -n '/^static const struct dpu_vbif_dynamic_ot_cfg sm7675_wb_ot_cfg\[\]/,/^};/p;
        /^static const struct dpu_vbif_cfg sm7675_vbif/,/^};/p' "$catalog" >> "$scratch/fixture.c"
sed -n '/^static void _dpu_vbif_apply_dynamic_ot_limit(/,/^}/p;
        /^static u32 _dpu_vbif_get_ot_limit(/,/^}/p' "$driver" >> "$scratch/fixture.c"
cat >> "$scratch/fixture.c" <<'C'
static u32 previous;
static u32 readback(struct dpu_hw_vbif *vbif, u32 xin_id, bool rd)
{
    assert(vbif->cap == &sm7675_vbif);
    assert(xin_id == 6 || xin_id == 10);
    assert(!rd);
    return previous;
}

static void check_transition(struct dpu_hw_vbif *vbif, u32 client,
                             u32 width, u32 height, u32 fps,
                             bool standalone, u32 expected)
{
    struct dpu_vbif_set_ot_params request = {
        .xin_id = client, .width = width, .height = height,
        .frame_rate = fps, .is_wfd = standalone,
    };

    previous = 0;
    assert(_dpu_vbif_get_ot_limit(vbif, &request) == expected);
    previous = expected;
    assert(_dpu_vbif_get_ot_limit(vbif, &request) == 0);
    previous = expected == 32 ? 2 : 32;
    assert(_dpu_vbif_get_ot_limit(vbif, &request) == expected);
}
int main(void)
{
    struct dpu_hw_vbif vbif = { .cap = &sm7675_vbif };
    struct dpu_vbif_set_ot_params params = {
        .is_wfd = true, .width = 1920, .height = 1080, .frame_rate = 30,
    };
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 2);
    params.frame_rate = 31;
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 6);
    params.frame_rate = 60;
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 6);
    params.frame_rate = 61;
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 16);
    params.width = 3840;
    params.height = 2160;
    params.frame_rate = 60;
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 16);
    params.frame_rate = 61;
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 32);
    params.frame_rate = 30;
    params.is_wfd = false;
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 32);
    params.rd = true;
    assert(_dpu_vbif_get_ot_limit(&vbif, &params) == 40);

    /* Actual writeback clients and repeated jobs with unchanged readback. */
    vbif.ops.get_limit_conf = readback;
    const u32 clients[] = {6, 10};
    for (unsigned i = 0; i < ARRAY_SIZE(clients); ++i) {
        u32 id = clients[i];
        check_transition(&vbif, id, 1280, 720, 60, true, 2);
        check_transition(&vbif, id, 1920, 1080, 60, true, 6);
        check_transition(&vbif, id, 1920, 1200, 60, true, 16);
        check_transition(&vbif, id, 3200, 2136, 60, true, 16);
        check_transition(&vbif, id, 3200, 2136, 144, true, 32);
        check_transition(&vbif, id, 1280, 720, 60, false, 32);
        check_transition(&vbif, id, 3200, 2136, 60, false, 32);
    }
    puts("PASS: Cliffs writeback rate boundaries, concurrent default and retained read limit");
}
C
"${CC:-gcc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined "$scratch/fixture.c" -o "$scratch/check"
UBSAN_OPTIONS=halt_on_error=1 "$scratch/check"
