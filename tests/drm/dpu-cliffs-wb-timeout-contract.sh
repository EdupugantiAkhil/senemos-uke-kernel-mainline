#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the production WB ownership transfer with a deterministic IRQ and CTL.
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
wb=$1/drivers/gpu/drm/msm/disp/dpu1/dpu_encoder_phys_wb.c
{
cat <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,y) ((x)=(y))
#define spin_lock_irqsave(l,f) do { (f)=1; assert(!locked); locked=true; } while (0)
#define spin_unlock_irqrestore(l,f) do { assert((f) && locked); locked=false; } while (0)
#define atomic_add_unless(p,d,c) do { if (*(p)!=(c)) *(p)+=(d); } while (0)
#define drm_encoder_mask(enc) 2
#define dpu_encoder_helper_get_cwb_mask(p) cwb
#define to_dpu_encoder_phys_wb(p) ((struct dpu_encoder_phys_wb *)(p))
#define INTR_IDX_WB_DONE 0
#define KICKOFF_TIMEOUT_MS 1
#define DPU_ENC_ERR_NEEDS_HW_RESET 3
#define DPU_ENCODER_FRAME_EVENT_ERROR 2
#define msm_disp_snapshot_state(d) ((void)0)
#define dpu_encoder_frame_done_callback(e,p,status) assert((status)==2)
#define dpu_encoder_helper_wait_for_irq(p,i,cb,info) ((void)(info), wait_status)
typedef unsigned u32;
struct drm_writeback_connector { int count, error; };
struct dpu_hw_vbif { struct { bool (*get_halt_ctrl)(struct dpu_hw_vbif *, u32); } ops; };
struct dpu_hw_ctl { struct {
    void (*clear_pending_flush)(struct dpu_hw_ctl *);
    bool reset, reset_intf_cfg;
} ops; };
struct dpu_encoder_wait_info { int *wq, *atomic_cnt, timeout_ms; };
struct drm_crtc { struct mask { unsigned encoder_mask; } *state; };
struct dpu_encoder_phys {
    struct kms { int *catalog; struct dpu_hw_vbif *hw_vbif; } *dpu_kms;
    struct enc { struct drm_crtc *crtc; } *parent;
    struct wb { struct caps { u32 xin_id; } *caps; } *hw_wb;
    struct dpu_hw_ctl *hw_ctl;
    int retire_disable_error, enable_state, pending_kickoff_cnt, pending_kickoff_wq;
};
struct dpu_encoder_phys_wb {
    struct dpu_encoder_phys base;
    struct drm_writeback_connector *active_conn;
    bool clone_mode, wb_failed, timeout_retired;
    int wb_done_timeout_cnt;
};
static bool locked, cwb, idle, late;
static int dpu_sm7675_cfg, stage, wait_status, reset_error;
static void drm_writeback_signal_completion(struct drm_writeback_connector *c, int rc)
{
    assert(!locked && !c->count);
    c->count++;
    c->error = rc;
}
C
sed -n '/^static void dpu_encoder_phys_wb_complete(/,/^}/p' "$wb"
cat <<'C'
static void clear(struct dpu_hw_ctl *ctl)
{
    assert(ctl && !stage && !locked);
    stage = 1;
}
static void dpu_encoder_helper_phys_cleanup(struct dpu_encoder_phys *p)
{
    assert(stage == 1 && !locked);
    stage = 2;
    p->retire_disable_error = reset_error;
    if (late)
        dpu_encoder_phys_wb_complete(p, 0);
}
static bool halted(struct dpu_hw_vbif *v, u32 xin)
{
    assert(v && stage == 2 && !reset_error && !locked && (xin == 6 || xin == 10));
    stage = 3;
    return idle;
}
C
sed -n '/^static bool dpu_wb_retire_timeout(/,/^}/p
        /^static void _dpu_encoder_phys_wb_handle_wbdone_timeout(/,/^}/p
        /^static int dpu_encoder_phys_wb_wait_for_commit_done(/,/^}/p' "$wb"
cat <<'C'
int main(void)
{
    for (unsigned i = 0; i < 13; ++i) {
        struct drm_writeback_connector conn = {0};
        struct dpu_hw_ctl ctl = { .ops = {clear, i != 5, i != 6} };
        struct dpu_hw_vbif vbif = { .ops = {i == 7 ? NULL : halted} };
        struct kms kms = { i == 4 ? NULL : &dpu_sm7675_cfg, &vbif };
        struct mask state = {i == 3 ? 3U : 2U};
        struct drm_crtc crtc = {&state};
        struct enc enc = {i == 8 ? NULL : &crtc};
        struct caps caps = {i % 2 ? 6U : 10U};
        struct wb hw = {&caps};
        struct dpu_encoder_phys_wb wb = {
            .base = {.parent=&enc, .dpu_kms=&kms, .hw_ctl=&ctl, .hw_wb=&hw,
                     .pending_kickoff_cnt=1},
            .clone_mode = i == 1, .active_conn = &conn
        };
        stage = 0;
        cwb = i == 2;
        late = i == 12;
        idle = i != 10;
        reset_error = i == 9 ? -EIO : 0;
        wait_status = i == 0 ? 0 : -ETIMEDOUT;
        if (!i)
            dpu_encoder_phys_wb_complete(&wb.base, 0);
        int result = dpu_encoder_phys_wb_wait_for_commit_done(&wb.base);
        assert(!locked && !wb.base.pending_kickoff_cnt);
        if (!i) {
            assert(!result && conn.count == 1 && !conn.error && !wb.wb_failed && !stage);
            continue;
        }
        assert(wb.wb_failed && wb.wb_done_timeout_cnt == 1);
        assert(stage == (i < 9 ? 0 : i == 9 ? 2 : 3));
        assert(result == (i >= 11 ? -EWOULDBLOCK : -ETIMEDOUT));
        assert(wb.timeout_retired == (i >= 11));
        assert(result == dpu_encoder_phys_wb_wait_for_commit_done(&wb.base));
        if (i >= 11) {
            assert(!wb.active_conn && conn.count == 1 && conn.error == -ETIMEDOUT);
            dpu_encoder_phys_wb_complete(&wb.base, 0);
            assert(conn.count == 1);
        } else {
            assert(wb.active_conn == &conn && !conn.count);
        }
    }
}
C
} >"$work/wb.c"
"${CC:-gcc}" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    "$work/wb.c" -o "$work/wb"
"$work/wb"
echo 'Standalone WB error fences, late IRQ, failed reset, busy VBIF and clone exclusion passed.'
