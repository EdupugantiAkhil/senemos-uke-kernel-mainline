// SPDX-License-Identifier: GPL-2.0-only
/* Host exercise of the actual mode tables and V4L2 timing functions. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <linux/v4l2-subdev.h>
#include <linux/media-bus-format.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define OV13B10_UKE
#define OV13B10_LINK_FREQ_INDEX_0 0
#define OV13B10_LINK_FREQ_INDEX_1 1
#define do_div(n,d) ((n) /= (d))
#define to_ov13b10(sd) (&(sd)->sensor)
#define min_t(t,a,b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define clamp_t(t,n,a,b) ((t)(n) < (a) ? (a) : min_t(t,n,b))
#define DIV64_U64_ROUND_UP(n,d) (((n) + (d) - 1) / (d))
#define roundup(n,d) (DIV64_U64_ROUND_UP(n,d) * (d))
struct v4l2_ctrl {
	struct { s64 *p_s64; } p_cur;
	struct { u32 val; } cur;
	u32 minimum, maximum, step;
};
static int __v4l2_ctrl_s_ctrl(struct v4l2_ctrl *c, u32 n)
{
	assert(n >= c->minimum && n <= c->maximum);
	c->cur.val = n;
	return 0;
}
static u32 gcd(u32 a, u32 b)
{
	while (b) {
		u32 r = a % b;
		a = b;
		b = r;
	}
	return a;
}
struct reg_list { unsigned int num_of_regs; const u8 *regs; };
struct ov13b10_mode {
	u32 width, height, ppl, vts_def, vts_min, link_freq_index;
	bool hflip_keep_window_offset;
	struct reg_list reg_list, crop_regs;
};
struct ov13b10 {
	bool uke_power;
	unsigned int data_lanes, supported_modes_num;
	const struct ov13b10_mode *supported_modes;
};
struct v4l2_subdev_state;
struct v4l2_subdev { struct ov13b10 sensor; };
#include "sensor.inc"

static void check(const struct ov13b10_mode *modes, unsigned int count, unsigned int lanes, bool uke)
{
	struct v4l2_subdev sd = { { uke, lanes, count, modes } };

	for (unsigned int i = 0; i < count; ++i) {
		const struct ov13b10_mode *m = modes + i;
		struct v4l2_subdev_frame_interval_enum e = {
			.code = MEDIA_BUS_FMT_SGRBG10_1X10, .width = m->width, .height = m->height,
		};
		struct v4l2_subdev_frame_interval fi = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
		s64 hz = link_freq_to_pixel_rate(link_freq_menu_items[m->link_freq_index], lanes);
		struct v4l2_ctrl rate = { .p_cur.p_s64 = &hz };
		struct v4l2_ctrl hb = { .cur.val = m->ppl - m->width };
		struct v4l2_ctrl vb = {
			.minimum = m->vts_min - m->height,
			.maximum = OV13B10_VTS_MAX - m->height, .step = 1,
		};
		u32 def = m->vts_def;

		if (uke && lanes == 4 && m->width == 2104 && m->height == 1560)
			def = 3196;
		if (uke && lanes == 4 && m->width == 1364 && m->height == 768)
			def = 3202;
		for (e.index = 0; e.index < 3; e.index++) {
			int ret = ov13b10_enum_frame_interval(&sd, NULL, &e);

			if (e.index > 1 || (e.index && def == m->vts_min)) {
				assert(ret == -EINVAL);
				continue;
			}
			assert(!ret);
			fi.interval = e.interval;
			assert(!ov_camera_active_interval(&fi, m->width, m->height, &rate, &hb, &vb, true));
			assert(vb.cur.val + m->height == (e.index ? m->vts_min : def));
			assert(fi.interval.numerator == e.interval.numerator);
			assert(fi.interval.denominator == e.interval.denominator);
		}
	}
}

int main(void)
{
	for (unsigned int fitted = 0; fitted < 2; fitted++) {
		check(supported_4_lanes_modes, ARRAY_SIZE(supported_4_lanes_modes), 4, fitted);
		check(supported_2_lanes_modes, ARRAY_SIZE(supported_2_lanes_modes), 2, fitted);
	}
	puts("OV13B10: fitted and generic intervals, both lane counts and VBLANK round trips passed");
}
