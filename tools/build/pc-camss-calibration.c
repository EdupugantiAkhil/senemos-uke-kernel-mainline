// SPDX-License-Identifier: GPL-2.0-only
/* Synthetic input only. No firmware, device access, or factory records. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <endian.h>

typedef uint8_t u8;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef uint16_t u16, __be16, __le16;
typedef uint32_t u32, __le32;
typedef uint64_t u64, dma_addr_t;
struct firmware { const u8 *data; size_t size; };
struct v4l2_rect { s32 left, top; u32 width, height; };
struct v4l2_mbus_framefmt { u32 width, height, code, field; };
struct v4l2_subdev_sensor_readout {
	struct v4l2_mbus_framefmt format;
	struct v4l2_rect crop;
	bool hflip, vflip;
};
#define V4L2_FIELD_NONE 1
#define __packed __attribute__((packed))
#define U16_MAX UINT16_MAX
#define U32_MAX UINT32_MAX
#define S16_MIN INT16_MIN
#define S16_MAX INT16_MAX
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BIT(i) (1UL << (i))
#define GENMASK(h,l) ((BIT((h)+1)-1) & ~(BIT(l)-1))
#define FIELD_PREP(m,v) (((unsigned long)(v) << __builtin_ctzl(m)) & (m))
#define DIV_ROUND_UP(a,b) (((a)+(b)-1)/(b))
#define DIV_ROUND_CLOSEST(a,b) (((a)+(b)/2)/(b))
#define DIV_ROUND_CLOSEST_ULL DIV_ROUND_CLOSEST
#define ilog2(x) (63 - __builtin_clzll(x))
#define min(a,b) ((a)<(b)?(a):(b))
#define max(a,b) ((a)>(b)?(a):(b))
#define min_t(t,a,b) min((t)(a),(t)(b))
#define clamp(a,l,h) min(max(a,l),h)
#define clamp_t(t,a,l,h) clamp((t)(a),(t)(l),(t)(h))
#define div_s64(a,b) ((a)/(b))
#define div_s64_rem(a,b,r) (*(r)=(a)%(b),(a)/(b))
#define kmalloc_array(n,b,f) calloc(n,b)
#define kfree_sensitive free
#define EXPORT_SYMBOL_GPL(x)
#define le16_to_cpu le16toh
#define le32_to_cpu le32toh
#define cpu_to_le32 htole32

static u16 get_unaligned_be16(const u8 *p)
{
	return (p[0] << 8) | p[1];
}

static u32 crc32_le(u32 crc, const u8 *data, size_t len)
{
	while (len--) {
		crc ^= *data++;
		for (int i = 0; i < 8; i++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
	}
	return crc;
}

#include "calibration.inc"

static void checksum(u8 *data, size_t n)
{
	unsigned sum = 0;

	for (size_t i = 1; i < n - 1; i++)
		sum += data[i];
	data[n - 1] = sum % 255 + 1;
}

static void records(struct uke_lsc_samples *samples)
{
	u8 wb[11] = {1, 0, 1, 0, 2, 0, 3, 0, 4, 1};
	u8 data[1774] = {1};
	struct uke_wb_ratios ratios;
	struct uke_lsc_samples saved;

	checksum(wb, sizeof(wb));
	assert(!decode_wb(wb, sizeof(wb), &ratios));
	assert(ratios.red_over_green_q10 == 512 && ratios.blue_over_green_q10 == 768);
	assert(ratios.green_numerator == 1024 && ratios.green_denominator == 1025);
	wb[2] = 0;
	checksum(wb, sizeof(wb));
	assert(!decode_wb(wb, sizeof(wb), &ratios));
	assert(ratios.green_numerator == 1025 && ratios.green_denominator == 1024);
	for (int i = 0; i < 11; i++) {
		wb[i] ^= 1;
		assert(decode_wb(wb, sizeof(wb), &ratios) == -EBADMSG);
		wb[i] ^= 1;
	}
	for (int j = 0; j < 884; j++) {
		data[5+2*j] = (j+1) >> 8;
		data[6+2*j] = j+1;
	}
	checksum(data, sizeof(data));
	for (int flip = 3; flip >= 0; flip--) {
		assert(!decode_lsc(data, sizeof(data), flip & 1, flip & 2, samples));
		for (int j = 0; j < 221; j++) {
			int x = flip & 1 ? 16 - j%17 : j%17;
			int y = flip & 2 ? 12 - j/17 : j/17;
			for (int p = 0; p < 4; p++)
				assert(samples->response[p][j] == (y*17+x)*4+p+1);
		}
	}
	saved = *samples;
	for (int i = 0; i < 1774; i++) {
		data[i] ^= 1;
		assert(decode_lsc(data, sizeof(data), true, false, samples) == -EBADMSG);
		data[i] ^= 1;
		assert(decode_lsc(data, i, true, false, samples) == -EBADMSG);
	}
	data[6] = 0;
	checksum(data, sizeof(data));
	assert(decode_lsc(data, sizeof(data), true, false, samples) == -EBADMSG);
	assert(!memcmp(&saved, samples, sizeof(saved)));
}

static void profile_crc(struct lsc_profile_file_v3 *v)
{
	const size_t header = sizeof(v->v2.mesh.header);

	v->v2.mesh.header.checksum =
		htole32(~crc32_le(~0U, (const u8 *)v + header, sizeof(*v) - header));
}

int main(void)
{
	struct uke_lsc_samples samples;
	struct lsc_profile_file_v3 v = {0};
	struct lsc_profile_file *mesh = &v.v2.mesh;
	struct firmware fw = { (const u8 *)&v, sizeof(v) };
	struct ife860_lsc_profile profile;
	struct ife860_lsc_factory factory;
	struct ife860_lsc_tables tables = {0};
	struct ife860_lsc_cdm_request cdm;
	struct v4l2_subdev_sensor_readout sensor = {
		.format = {2104, 1560, 1, V4L2_FIELD_NONE},
		.crop = {14, 18, 4208, 3120},
	};
	struct v4l2_mbus_framefmt sink = sensor.format;
	struct ife860_lsc_readout input = {&sensor, &sink, &sensor.crop};
	struct ife860_lsc_frame frame = {65536, 65536, 65536, 65536, 0};
	u32 regs[IFE860_LSC_REG_WORDS] = {0};
	__le32 dmi[IFE860_LSC_DMI_WORDS];

	records(&samples);
	memcpy(mesh->header.magic, "UKELSC01", 8);
	mesh->header.version = htole16(3);
	mesh->header.sensor = UKE_CAMERA_REAR;
	for (int i = 0; i < 4; i++) {
		mesh->aec[i].low = htole32(100+i*100);
		mesh->aec[i].high = htole32(120+i*100);
		for (int j = 0; j < 221; j++)
			mesh->golden[i][j] = htole16(samples.response[i][j]);
	}
	for (int k = 0; k < 65; k++)
		v.v2.curves.axis[k] = htole16(k * 4095 / 64);
	for (int i = 0; i < 8; i++) {
		mesh->cct[i].low = htole16(1000+i*1000);
		mesh->cct[i].high = htole16(1100+i*1000);
		for (int p = 0; p < 4; p++) {
			for (int j = 0; j < 221; j++)
				mesh->baseline[i][p][j] = htole32((1024 + i*20 + p) << 13);
			for (int j = 0; j < 65; j++)
				v.v2.curves.knots_q23[i][p][j] = htole32(1U << 23);
		}
	}
	v.low_light[3] = htole32(0x300);
	profile_crc(&v);
	assert(lsc_validate_profile(&fw, UKE_CAMERA_FRONT, 3, &profile) == -ENODEV);
	fw.size--;
	assert(lsc_validate_profile(&fw, UKE_CAMERA_REAR, 3, &profile) == -EINVAL);
	fw.size++;
	v.low_light[3] = 0;
	assert(lsc_validate_profile(&fw, UKE_CAMERA_REAR, 3, &profile) == -EBADMSG);
	profile_crc(&v);
	assert(lsc_validate_profile(&fw, UKE_CAMERA_REAR, 3, &profile) == -EBADMSG);
	v.low_light[3] = htole32(0x300);
	profile_crc(&v);
	assert(!lsc_validate_profile(&fw, UKE_CAMERA_REAR, 3, &profile));
	assert(!camss_ife860_lsc_select_profile(&profile, 160, 2550, &factory, &tables, regs));
	/* Halfway between leaves 1 and 2, then halfway back to leaf 0. */
	assert(factory.baseline_q23[0][0] == (1039 << 13));
	for (int i = 0; i < 8; i++) {
		sensor.hflip = i & 1;
		sensor.vflip = i & 2;
		sensor.format.width = sink.width = i & 4 ? 4208 : 2104;
		sensor.format.height = sink.height = i & 4 ? 3120 : 1560;
		assert(!camss_ife860_lsc_project_readout(&input, &factory, &samples,
							  &frame, &tables, regs));
		for (int p = 0; p < 4; p++)
			assert(tables.mesh[p][0] == 1039+p);
		for (int bank = 0; bank < 2; bank++) {
			assert(!camss_ife860_lsc_encode(&tables, regs, 0, bank, false, 1,
							 0x1000, dmi, &cdm));
			assert(le32toh(dmi[0]) == (1039U | (1040U << 14)));
			assert(le32toh(dmi[221]) == (1042U | (1041U << 14)));
			assert(!dmi[442]);
		}
	}
	sink.code++;
	assert(camss_ife860_lsc_project_readout(&input, &factory, &samples,
						&frame, &tables, regs) == -EPIPE);
	sink.code--;
	samples.response[2][220] = 0;
	assert(camss_ife860_lsc_project_readout(&input, &factory, &samples,
						&frame, &tables, regs) == -EBADMSG);
	regs[2] |= BIT(31);
	assert(camss_ife860_lsc_encode(&tables, regs, 0, 0, false, 1,
					0x1000, dmi, &cdm) == -ERANGE);
	puts("IFE860: 1785 EEPROM mutations, 1774 short records, v3 profile, 8 readouts and 2 banks passed");
	return 0;
}
