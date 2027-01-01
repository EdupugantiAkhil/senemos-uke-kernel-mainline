// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <limits.h>
#include <errno.h>
#include <string.h>
#include "uke-ssc-protocol.h"
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(*(a)))
#define SSC_FRONT_LIGHT 3
#define SSC_FLICKER_CHANNELS 7
#define SSC_SAMPLE_MAX UKE_SSC_VALUES_MAX
enum iio_chan_type { IIO_LIGHT };
#include "kind.h"
struct ssc_sensor {
	struct ssc_controller *controller;
	const struct ssc_description *description;
	struct { char *name; int stream_type; } attributes;
	bool standard_sar, stream_active, color_zero;
	u64 last_color_tick;
};
struct ssc_controller {
	struct ssc_sensor sensor[5], *pending_sensor;
	bool pending; int pending_command;
	u64 sar_ticks;
};
#define ssc_algorithm_event(...) (-ENOMSG)
#define ssc_feature_event(...) (-ENOMSG)
#define ssc_sar_standard(...) (-ENOMSG)
#define ssc_sar_physical(...) false
#include "als.h"
int main(void)
{
	const struct ssc_description d = { "ambient_light", "", "", SSC_LIGHT, IIO_LIGHT, 2, 1000000 };
	struct ssc_controller c = {};
	unsigned int n = 0;

	for (int rear = 0; rear <= 1; ++rear)
	for (int packed = 0; packed <= 1; ++packed)
	for (int status = 0; status <= 3; ++status)
	for (int count = 1; count <= 7; ++count)
	for (int fault = -1; fault < count; ++fault) {
		struct ssc_sensor *s = &c.sensor[3 + rear];
		s64 value[SSC_SAMPLE_MAX] = {};
		u8 wire[48], *p = wire;
		int ret;

		*s = (struct ssc_sensor){ &c, &d, { "stk_stk3bcx", 1 } };
		if (packed) {
			*p++ = 10;
			*p++ = count * 4;
		}
		for (int i = 0; i < count; i++) {
			float f = i == fault ? -1 : i + 1;
			if (!packed)
				*p++ = 13;
			memcpy(p, &f, sizeof(f));
			p += 4;
		}
		*p++ = 16;
		*p++ = status;
		struct uke_ssc_event e = {1025, 123, {wire, p - wire}};
		ret = ssc_sample_values(s, &e, value);
		assert(!ret == ((count == 2 || count == 6) && status && fault != 0));
		if (!ret) {
			assert(value[0] == 1000000);
			bool rgb = !rear && count == 6 && status == 3 && fault < 3;
			for (int i = 1; i <= 3; ++i)
				assert(value[i] == (rgb ? (3 + i) * 1000 : 0));
		}
		n++;
	}
	assert(n == 560);
	printf("STK3BCx decoder: %u optical packets passed\n", n);
}
