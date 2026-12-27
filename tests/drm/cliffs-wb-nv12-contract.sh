#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Replay the fitted, single-buffer DRM -> Iris layout on the PC.
set -euo pipefail
root=$(realpath -e "${1:?kernel source}")
dpu=$root/drivers/gpu/drm/msm/disp/dpu1
iris=$root/drivers/media/platform/qcom/iris/iris_buffer.c
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
sed -n '/^static const u32 sm7675_wb2_formats\[\]/,/^};/p' "$dpu/catalog/dpu_10_1_sm7675.h" |grep -q 'DRM_FORMAT_NV12'
sed -n '/^static bool dpu_wb_iris_layout(/,/^}/p' "$dpu/dpu_writeback.c" >gate.h
sed -n '/^#define [YUV]*_\(STRIDE\|SCANLINE\)_ALIGN /p; /^static u32 iris_yuv_buffer_size_nv12(/,/^}/p' "$iris" >iris.h
cat >layout.c <<'C'
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define ALIGN(x,a) (((x)+((a)-1)) & ~((typeof(x))((a)-1)))
#define PIXELS_4K 4096
#define DECODER 1
struct v4l2_format { struct { struct { u32 width,height; } pix_mp; } fmt; };
struct iris_inst { int domain; struct v4l2_format *fmt_src,*fmt_dst; };
struct gem { u64 size; };
struct drm_framebuffer { u32 width,height,pitches[2],offsets[2]; struct gem *obj[2]; };
#include "iris.h"
#include "gate.h"
static void layout(u32 w, u32 h) {
    struct v4l2_format fmt = { .fmt.pix_mp = {w, h} };
    struct iris_inst inst = { .fmt_src=&fmt };
    struct gem mem = { iris_yuv_buffer_size_nv12(&inst) }, other = mem;
    u32 pitch = ALIGN(w,128);
    struct drm_framebuffer fb = {w,h,{pitch,pitch},{0,pitch*ALIGN(h,32)},{&mem,&mem}};
    assert(dpu_wb_iris_layout(&fb));
    mem.size--;
    assert(!dpu_wb_iris_layout(&fb));
    mem.size++;
    fb.obj[1]=&other;
    assert(!dpu_wb_iris_layout(&fb));
    fb.obj[1]=&mem;
    for (int i=0; i<=1; ++i) {
        fb.offsets[i]+=4;
        assert(!dpu_wb_iris_layout(&fb));
        fb.offsets[i]-=4;
        fb.pitches[i]+=128;
        assert(!dpu_wb_iris_layout(&fb));
        fb.pitches[i]-=128;
    }
    fb.width--;
    assert(!dpu_wb_iris_layout(&fb));
    fb.width++;
    fb.height--;
    assert(!dpu_wb_iris_layout(&fb));
    fb.height++;
    fb.offsets[1]=pitch*h;
    assert(dpu_wb_iris_layout(&fb)==(h%32==0));
}
int main(void) {
    layout(1280,720); layout(1920,1080); layout(3840,2160);
    for (u32 w=128; w<=4096; w+=2) layout(w,1080);
    for (u32 h=128; h<=4096; h+=2) layout(1920,h);
    puts("WB2 linear NV12 and Iris geometry checks passed");
}
C
"${CC:-cc}" -std=gnu11 -O2 -Wall -Werror -fsanitize=undefined -fno-sanitize-recover=all layout.c -o test
./test
