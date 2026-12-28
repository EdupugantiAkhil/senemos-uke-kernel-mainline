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

/* Supply the inputs just after hardware decryption status was checked. */
enum { DP_RX_MPDU_ERR_FCS = 1, DP_RX_MPDU_ERR_TKIP_MIC = 2 };
struct ieee80211_rx_status { u32 flag; };

static void receive(struct ath11k_base *ab, struct hal_rx_desc *rx_desc,
		    struct ieee80211_rx_status *rx_status, bool fill_crypto_hdr,
		    bool first, bool is_decrypted, u32 err_bitmap)
{
	struct { struct ath11k_base *ab; } radio = { ab }, *ar = &radio;
	struct { bool is_first_msdu; } control = { first }, *rxcb = &control;
	enum hal_encrypt_type enctype = HAL_ENCRYPT_TYPE_CCMP_128;

#include "receive.inc"
}

static void check_sequence(struct hal_rx_desc d)
{
	struct ath11k_hw_ops ops = {
		.rx_desc_get_crypto_info = ath11k_hw_qcn9074_rx_desc_get_crypto_info,
	};
	struct ath11k_base ab = { .hw_params.hw_ops = &ops };
	const u32 common = RX_FLAG_NO_SIGNAL_VAL | RX_FLAG_DECRYPTED |
			   RX_FLAG_MMIC_STRIPPED;
	const u32 unicast = common | RX_FLAG_IV_STRIPPED | RX_FLAG_PN_VALIDATED;
	const u32 group = common | RX_FLAG_MIC_STRIPPED | RX_FLAG_ICV_STRIPPED;
	struct ieee80211_rx_status status = { RX_FLAG_NO_SIGNAL_VAL };
	const u8 expected[] = { 0x11, 0x22, 0, 0x60, 0x33, 0x44, 0x55, 0x66 };
	u8 *iv = d.header + 24;

	d.u.qcn9074.mpdu_start.info12 = htole32(0x60);
	d.header[0] = 0x08;
	for (d.decap = 0; d.decap < RAW; d.decap++) {
		receive(&ab, &d, &status, false, true, true, 0);
		assert(status.flag == unicast && !memcmp(iv, zero, 8));
		receive(&ab, &d, &status, true, true, true, 0);
		assert(status.flag == group && !memcmp(iv, expected, 8));
		memset(iv, 0, 8);
		receive(&ab, &d, &status, false, true, true, 0);
		assert(status.flag == unicast && !memcmp(iv, zero, 8));
		receive(&ab, &d, &status, true, false, true, 0);
		assert(status.flag == group && !memcmp(iv, zero, 8));
		receive(&ab, &d, &status, true, true, false, DP_RX_MPDU_ERR_FCS);
		assert(status.flag == (RX_FLAG_NO_SIGNAL_VAL | RX_FLAG_FAILED_FCS_CRC));
		assert(!memcmp(iv, zero, 8));
		receive(&ab, &d, &status, true, true, false, DP_RX_MPDU_ERR_TKIP_MIC);
		assert(status.flag == (RX_FLAG_NO_SIGNAL_VAL | RX_FLAG_MMIC_ERROR));
		assert(!memcmp(iv, zero, 8));
		receive(&ab, &d, &status, true, true, false, 0);
		assert(status.flag == RX_FLAG_NO_SIGNAL_VAL && !memcmp(iv, zero, 8));
		cases += 7;
	}
}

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
	check_sequence(d);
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
