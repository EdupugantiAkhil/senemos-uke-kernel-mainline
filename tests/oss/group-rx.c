// SPDX-License-Identifier: BSD-3-Clause-Clear
/* Host fixture for the WCN6750 RX descriptor and header copy. */
#include <assert.h>
#include <endian.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t __le16;
typedef uint32_t u32, __le32;
typedef uint64_t u64;
#define __packed __attribute__((packed))
#define ETH_ALEN 6
#define BIT(n) (1U << (n))
#define GENMASK(h, l) ((~0U << (l)) & (~0U >> (31 - (h))))
#define FIELD_GET(m, v) (((v) & (m)) >> __builtin_ctz(m))
#define __le16_to_cpu le16toh
#define __le32_to_cpu le32toh
#include "start.h"

_Static_assert(offsetof(struct rx_mpdu_start_qcn9074, pn) == 12, "PN offset");
_Static_assert(offsetof(struct rx_mpdu_start_qcn9074, info12) == 48, "Key ID offset");

enum hal_encrypt_type {
	HAL_ENCRYPT_TYPE_CCMP_128, HAL_ENCRYPT_TYPE_CCMP_256,
	HAL_ENCRYPT_TYPE_GCMP_128, HAL_ENCRYPT_TYPE_AES_GCMP_256,
	HAL_ENCRYPT_TYPE_OPEN,
};
enum { DP_RX_DECAP_TYPE_NATIVE_WIFI, DP_RX_DECAP_TYPE_ETHERNET2_DIX, RAW };
struct ieee80211_hdr { __le16 frame_control; };
struct hal_rx_desc {
	struct { struct { struct rx_mpdu_start_qcn9074 mpdu_start; } qcn9074; } u;
	u8 decap;
	_Alignas(2) u8 header[120];
};
struct ath11k_hw_ops {
	bool (*rx_desc_get_crypto_info)(struct hal_rx_desc *, u64 *, u8 *);
};
struct ath11k_base { struct { struct ath11k_hw_ops *hw_ops; } hw_params; };
#define ath11k_dp_rx_h_80211_hdr(ab, desc) ((desc)->header)
#define ath11k_dp_rx_h_msdu_start_decap_type(ab, desc) ((desc)->decap)
#define IEEE80211_CCMP_HDR_LEN 8
#define ieee80211_is_data_present(fc) ((le16toh(fc) & 0x4c) == 8)
#define ieee80211_has_protected(fc) (le16toh(fc) & 0x4000)
#define ieee80211_hdrlen(fc) ((le16toh(fc) & 0x80) ? 26 : 24)
static const u8 zero[8];
#define memchr_inv(p, c, n) memcmp(p, zero, n)
#include "driver.h"

static unsigned int cases;

static void check(struct hal_rx_desc d, enum hal_encrypt_type cipher,
		  const u8 *expected, bool supported)
{
	struct ath11k_hw_ops ops = {};
	struct ath11k_base ab = { .hw_params.hw_ops = &ops };
	struct hal_rx_desc before;
	__le16 fc;

	if (supported)
		ops.rx_desc_get_crypto_info = ath11k_hw_qcn9074_rx_desc_get_crypto_info;
	memcpy(&before, &d, sizeof(d));
	memcpy(&fc, d.header, sizeof(fc));
	if (expected)
		memcpy(before.header + ieee80211_hdrlen(fc), expected, 8);
	ath11k_dp_rx_h_fill_group_iv(&ab, &d, cipher);
	assert(!memcmp(&before, &d, sizeof(d)));
	cases++;
}

int main(void)
{
	struct hal_rx_desc d = {};
	struct rx_mpdu_start_qcn9074 *s = &d.u.qcn9074.mpdu_start;

	s->pn[0] = htole32(0x44332211);
	s->pn[1] = htole32(0xbeef6655);
	s->info10 = htole16(BIT(13));
	s->info11 = htole32(BIT(0) | BIT(9));
	d.header[1] = 0x40;
	for (int qos = 0; qos < 2; qos++) {
		d.header[0] = qos ? 0x88 : 0x08;
		for (int key = 0; key < 4; key++) {
			u8 id = 0x20 | (key << 6);
			u8 expected[] = { 0x11, 0x22, 0, id, 0x33, 0x44, 0x55, 0x66 };

			s->info12 = htole32(0x12340000 | id);
			for (d.decap = 0; d.decap < RAW; d.decap++)
				for (int c = 0; c < HAL_ENCRYPT_TYPE_OPEN; c++)
					check(d, c, expected, true);
		}
	}
	check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, true); /* raw */
	d.decap = DP_RX_DECAP_TYPE_NATIVE_WIFI;
	check(d, HAL_ENCRYPT_TYPE_OPEN, NULL, true);
	check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, false);
	for (int i = 26; i < 34; i++) {
		d.header[i] = 1;
		check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, true);
		d.header[i] = 0;
	}
	d.header[1] = 0;
	check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, true);
	d.header[1] = 0x40;
	d.header[0] = 0x48;
	check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, true);
	d.header[0] = 0x08;
	s->info10 = 0;
	check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, true);
	s->info10 = htole16(BIT(13));
	s->info11 = htole32(BIT(9));
	check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, true);
	s->info11 = htole32(BIT(0));
	check(d, HAL_ENCRYPT_TYPE_CCMP_128, NULL, true);
	printf("PASS %u synthetic WCN6750 group RX cases\n", cases);
}
