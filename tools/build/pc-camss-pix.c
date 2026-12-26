// SPDX-License-Identifier: GPL-2.0-only
/* Host model of the videobuf2 DMA view. All IOVAs are synthetic. */
#include <assert.h>
#include <errno.h>
#include <linux/videodev2.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef uint64_t u64;
#define U32_MAX UINT32_MAX
#define BIT_ULL(n) (1ULL << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*a))
#define ALIGN(n, a) (((n) + (a) - 1) & ~((a) - 1))
#define IS_ALIGNED(n, a) (!((n) & ((a) - 1)))
#define roundup(n, a) ALIGN(n, a)
#define round_down(n, a) ((n) & ~((a) - 1))
#define DIV_ROUND_UP(n, a) (((n) + (a) - 1) / (a))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define clamp_t(t, v, a, b) min_t(t, max_t(t, v, a), b)
#include "layout.inc"

struct ratio { u32 numerator, denominator; };
struct camss_format_info {
	u32 pixelformat, planes;
	struct ratio hsub[3], vsub[3];
	u32 bpp[3];
};
struct camss_video {
	u32 bpl_alignment;
	bool line_based, rdi860_padded_raw10, ife860_ubwc;
	const struct camss_format_info *formats;
	int nformats;
	struct v4l2_format active_fmt;
	struct camss_ife860_ubwc_layout ubwc;
};
struct scatterlist { u64 dma; u32 len; };
struct sg_table { struct scatterlist *sgl; u32 nents; };
struct vb2_buffer {
	struct sg_table *sgt;
	struct { u32 data_offset, size; } planes[1];
};
struct camss_buffer { u64 addr[3]; };
#define sg_dma_address(s) ((s)->dma)
#define sg_dma_len(s) ((s)->len)
#define vb2_plane_size(v, i) ((v)->planes[i].size)
#define vb2_dma_sg_plane_desc(v, i) ((v)->sgt)
#define for_each_sgtable_dma_sg(t, sg, i) \
	for ((i) = 0, (sg) = (t)->sgl; (i) < (t)->nents; ++(i), ++(sg))
#define camss_format_get_bpl_alignment(f) 16
#include "pix.inc"

static unsigned int layouts, refusals;

static void exercise(u32 fourcc, u32 w, u32 h, u32 expected)
{
	const struct camss_format_info fi = {
		.pixelformat = V4L2_PIX_FMT_NV12, .planes = 1,
		.hsub = {{1, 1}}, .vsub = {{2, 3}}, .bpp = {8},
	};
	struct camss_video v = { .formats = &fi, .nformats = 1, .ife860_ubwc = true };
	struct v4l2_pix_format_mplane *p = &v.active_fmt.fmt.pix_mp;
	struct v4l2_plane_pix_format *plane = &p->plane_fmt[0];
	struct camss_buffer b = {};
	struct scatterlist sg[2] = {{ 0x400000, 256 }, { 0x400100, 0 }};
	struct sg_table t = { sg, 2 };
	struct vb2_buffer vb = { .sgt = &t };
	u32 size, uv;

	p->width = w;
	p->height = h;
	p->pixelformat = fourcc;
	for (int pass = 0; pass < 2; ++pass) {
		assert(!__video_try_fmt(&v, &v.active_fmt));
		assert(p->pixelformat == fourcc && p->num_planes == 1);
		assert(p->width == w && p->height == h);
	}
	size = plane->sizeimage;
	assert(!expected || expected == size);
	if (fourcc == V4L2_PIX_FMT_NV12) {
		uv = plane->bytesperline * h;
		assert(plane->bytesperline >= w && plane->bytesperline < w + 256);
		assert(size == uv + uv / 2);
	} else {
		assert(!camss_ife860_ubwc_layout(fourcc, w, h, &v.ubwc));
		uv = v.ubwc.plane[1].data_offset;
		assert(uv < size && uv > v.ubwc.plane[1].meta_offset);
	}
	assert(uv % 256 == 0);
	vb.planes[0].size = size;
	sg[1].len = size - sg[0].len;
	assert(!camss_ife860_prepare(&vb, &v, &b));
	assert(b.addr[0] == sg[0].dma && b.addr[1] == sg[0].dma + uv);
	sg[0].dma += 0x100000;
	sg[1].dma += 0x100000;
	assert(!camss_ife860_prepare(&vb, &v, &b));
	assert(b.addr[0] == sg[0].dma && b.addr[1] == sg[0].dma + uv);
#define REFUSE(field, value) do { \
	__typeof__(field) saved = (field); \
	(field) = (value); \
	assert(camss_ife860_prepare(&vb, &v, &b) == -EINVAL); \
	assert(b.addr[0] == 0x500000 && b.addr[1] == 0x500000 + uv); \
	(field) = saved; \
	refusals++; \
} while (0)
	REFUSE(vb.sgt, NULL);
	REFUSE(t.sgl, NULL);
	REFUSE(t.nents, 0);
	REFUSE(vb.planes[0].size, size - 1);
	REFUSE(vb.planes[0].data_offset, 1);
	REFUSE(p->num_planes, 2);
	REFUSE(p->width, 0);
	REFUSE(p->height, h - 1);
	REFUSE(plane->sizeimage, size - 1);
	REFUSE(plane->bytesperline, plane->bytesperline + 16);
	REFUSE(sg[0].len, 0);
	REFUSE(sg[1].len, sg[1].len - 1);
	REFUSE(sg[1].dma, sg[1].dma + 1);
	REFUSE(sg[1].dma, sg[1].dma - 1);
	if (fourcc != V4L2_PIX_FMT_NV12) {
		REFUSE(v.ubwc.plane[1].meta_offset, 0);
		REFUSE(v.ubwc.plane[1].data_offset, size);
		REFUSE(v.ubwc.plane[0].frame_size, size);
	}
	t.nents = 1;
	sg[0].len = size;
	REFUSE(sg[0].dma, 0x500001);
	REFUSE(sg[0].dma, BIT_ULL(32));
	REFUSE(sg[0].dma, BIT_ULL(32) - 256);
	sg[0].dma = BIT_ULL(32) - ALIGN(size, 4096U);
	assert(!camss_ife860_prepare(&vb, &v, &b));
	layouts++;
}

static void raw_pitch(u32 fourcc, u32 width, u32 height, bool full,
		      u32 planes, u32 request, u32 expected)
{
	const struct camss_format_info fi = {
		.pixelformat = fourcc, .planes = 1,
		.hsub = {{1, 1}}, .vsub = {{1, 1}}, .bpp = {10},
	};
	struct camss_video v = { .formats = &fi, .nformats = 1, .rdi860_padded_raw10 = full };
	struct v4l2_pix_format_mplane *pix = &v.active_fmt.fmt.pix_mp;

	pix->width = width;
	pix->height = height;
	pix->pixelformat = fourcc;
	pix->num_planes = planes;
	pix->plane_fmt[0].bytesperline = request;
	for (int pass = 0; pass < 2; pass++) {
		assert(!__video_try_fmt(&v, &v.active_fmt));
		assert(pix->pixelformat == fourcc && pix->num_planes == 1);
		assert(pix->width == width && pix->height == height);
		assert(pix->plane_fmt[0].bytesperline == expected);
		assert(pix->plane_fmt[0].sizeimage == expected * height);
	}
}

static void check_raw(void)
{
	const u32 orders[] = { V4L2_PIX_FMT_SBGGR10P, V4L2_PIX_FMT_SGBRG10P,
			       V4L2_PIX_FMT_SGRBG10P, V4L2_PIX_FMT_SRGGB10P };

	for (unsigned i = 0; i < ARRAY_SIZE(orders); i++) {
		u32 f = orders[i];

		raw_pitch(f, 4208, 3120, true, 0, 0, 5376);
		raw_pitch(f, 3280, 2460, true, 0, 0, 4352);
		raw_pitch(f, 4208, 3120, true, 1, 5264, 5264);
		raw_pitch(f, 4208, 3120, true, 1, 5376, 5376);
		raw_pitch(f, 4208, 3120, true, 1, 5377, 5392);
		raw_pitch(f, 4208, 3120, true, 1, UINT32_MAX, 65520);
		raw_pitch(f, 4208, 3120, false, 0, 0, 5264);
		for (u32 w = 4; w <= 8191; w += 4) {
			u32 row = ALIGN(w * 5 / 4, 16);

			raw_pitch(f, w, 2460, true, 0, 0, ALIGN(row, 256));
			raw_pitch(f, w, 2460, true, 1, row, row);
			raw_pitch(f, w, 2460, false, 0, 0, row);
		}
	}
	puts("RAW10: four Bayer orders, 6148 layouts each, two negotiations passed");
}

int main(void)
{
	const u32 formats[] = { V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_QC08C, V4L2_PIX_FMT_QC10C };
	const u32 rear[] = { 1566720, 1634304, 2379776 };
	const u32 front[] = { 2996352, 3162112, 4308992 };

	check_raw();
	for (int i = 0; i < 3; i++) {
		exercise(formats[i], 1360, 768, rear[i]);
		exercise(formats[i], 1632, 1224, front[i]);
		exercise(formats[i], 4928, 4096, 0);
		for (u32 h = 4; h <= 4096; h += 2)
			exercise(formats[i], 16 * (1 + (h / 2) % 308), h, 0);
	}
	printf("IFE860 PIX: %u layouts, %u rejections passed\n", layouts, refusals);
}
