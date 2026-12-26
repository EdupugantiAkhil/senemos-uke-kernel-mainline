// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint16_t u16, __le16;
typedef uint32_t u32, __le32;
typedef int32_t s32;
#define ETH_ALEN 6
#define __packed __attribute__((packed))
#define WMI_TLV_TAG 0xffff0000u
#define WMI_TLV_LEN 0x0000ffffu
#define FIELD_PREP(m,v) (((unsigned)(v) << __builtin_ctz(m)) & (m))
#define BIT(n) (1u << (n))
#define U16_MAX UINT16_MAX
#define cpu_to_le16(v) (v)
#define cpu_to_le32(v) (v)
#define le16_to_cpu(v) (v)
#define le32_to_cpu(v) (v)
static u32 get_unaligned_le32(const u8 *p) { u32 v; memcpy(&v,p,4); return v; }
struct completion { unsigned count; };
#define complete(p) ((p)->count++)
struct ath11k_pdev { struct ath11k *ar; };
struct ath11k_base { struct ath11k_pdev *pdevs_active[1]; bool fw; int base_lock; struct ath11k_nan_query *nan_query; struct { bool svc_map; } wmi_ab; };
struct sk_buff { const u8 *data; unsigned len; bool nonlin; };
#define skb_is_nonlinear(s) ((s)->nonlin)
#define skb_headlen(s) ((s)->len)
#define spin_lock_bh(p) assert((*p)++ == 0)
#define spin_unlock_bh(p) assert(--(*p) == 0)
#define lockdep_assert_held(p) assert(*p)
#define ath11k_mac_uke_beacon_filter_station(a,v) ((v)->station)
#define ath11k_mac_uke_wcn6750_fw(a) ((a)->fw)
#define test_bit(n,map) (map)
#define ether_addr_equal(a,b) (!memcmp(a,b,6))
#define ether_addr_copy(a,b) memcpy(a,b,6)
static bool is_valid_ether_addr(const u8 *a) { return !(a[0]&1) && memcmp(a,"\0\0\0\0\0\0",6); }
enum { WMI_SCAN_PRIORITY_LOW=1, WMI_SCAN_PRIORITY_MEDIUM=2, SCAN_DWELL_MODE_MODERATE=2,
       NL80211_SCAN_FLAG_LOW_PRIORITY=1, NL80211_SCAN_FLAG_LOW_POWER=2, NL80211_SCAN_FLAG_HIGH_ACCURACY=4 };
struct ieee80211_vif_cfg { bool assoc; size_t ssid_len; u8 ssid[32]; };
struct ieee80211_vif { bool station; struct ieee80211_vif_cfg cfg; };
struct cfg80211_scan_request { int n_ssids, duration, flags; u8 bssid[6]; struct { u8 ssid[32]; size_t ssid_len; } ssids[2]; };
struct scan_req_params { int scan_priority, adaptive_dwell_time_mode; struct { u8 addr[6]; } bssid_list[1]; };
struct ath11k_nan { int lock; struct completion done; u16 transaction, expected, role, handle, owner, name_max, info_max, user_id; bool active, stopping; int result; };
struct ath11k { struct ath11k_nan nan; uint64_t allocated_vdev_map; bool fw; int conf_mutex, data_lock; struct ath11k_base *ab; };
#include "types.inc"
struct ath11k_vif { bool is_up; struct ieee80211_vif *vif; struct ath11k *ar; struct ath11k_cqm cqm; u8 bssid[6]; };
#include "fixture.inc"
#include "driver.inc"
static void test_query(void)
{
	struct ath11k_nan_cap_req cmd;
	const u8 expected[] = {4,0,1,1,8,0,0,0,8,0,17,0,0x11,2,8,0,0,0,0x34,0x12,
			       12,0,18,0,8,0,0xf1,2,0,0,0,0,4,0,0,0};
	ath11k_nan_pack_query(&cmd,0x1234);
	assert(sizeof(cmd)==sizeof(expected) && !memcmp(&cmd,expected,sizeof(cmd)));
	struct ath11k_nan_query q = {.transaction=0x1234};
	u32 buf[] = {0x01020004,60,0x0011003c,0x003c0221,0x12340000,0,0,1,7,8,255,0,0,24,0,0,4,9,0x120000};
	assert(sizeof(q.caps)==60);
	for (size_t n=0;n<sizeof(buf);n++) {
		u8 *p=malloc(n+1);
		memcpy(p+1,buf,n);
		assert(ath11k_nan_parse_query(p+1,n,&q)==(n==72?0:-EBADMSG));
		free(p);
	}
	assert(!ath11k_nan_parse_query((void *)buf,sizeof(buf),&q));
	assert(q.caps.clusters==1 && q.caps.ndi==4 && q.caps.ndp==9 && q.caps.service_info==24);
	for (unsigned i=0;i<20;i++) {
		if (i==16 || i==17) continue;
		for(unsigned j=0;j<8;j++) {
			((u8 *)buf)[i]^=BIT(j);
			assert(ath11k_nan_parse_query((void *)buf,sizeof(buf),&q)==-EBADMSG);
			((u8 *)buf)[i]^=BIT(j);
		}
	}
	buf[5]=9;
	assert(ath11k_nan_parse_query((void *)buf,sizeof(buf),&q)==-EREMOTEIO);
	buf[5]=0;
	u32 err[]={0x01020004,12,0x11000c,0x000c0001,0x12340000,2};
	assert(ath11k_nan_parse_query((void *)err,sizeof(err),&q)==-EREMOTEIO);
	struct ath11k_base ab={.nan_query=&q};
	struct sk_buff skb={.data=(void *)buf,.len=sizeof(buf)};
	q.transaction++;
	ath11k_nan_event(&ab,&skb);
	assert(ab.nan_query==&q && !q.done.count);
	q.transaction--;
	ath11k_nan_event(&ab,&skb);
	ath11k_nan_event(&ab,&skb);
	assert(!ab.nan_query && q.done.count==1 && !q.result);
}
static void test_roam(void)
{
	struct ath11k_base ab={.wmi_ab.svc_map=true};
	struct ath11k ar={.ab=&ab,.conf_mutex=1,.fw=true};
	struct ieee80211_vif vif={.station=true,.cfg={.assoc=true,.ssid_len=4,.ssid="same"}};
	struct ath11k_cqm c={.request=5,.weak=true,.bssid={2,0,0,0,0,1}};
	struct ath11k_vif v={.is_up=true,.vif=&vif,.ar=&ar,.cqm=c,.bssid={2,0,0,0,0,1}};
	struct cfg80211_scan_request req={.n_ssids=1,.ssids={{.ssid_len=4,.ssid="same"}}};
	for (unsigned i=0;i<16384;i++) {
		struct scan_req_params a={.scan_priority=1};
		v.is_up=!(i&1); vif.cfg.assoc=!(i&2); vif.station=!(i&4); ab.fw=!(i&8);
		ab.wmi_ab.svc_map=!(i&16); c.weak=!(i&32); c.pending=!!(i&64);
		c.request=!(i&128); c.bssid[5]=(i&256)?3:1;
		req.duration=i&512; req.flags=(i>>10)&7; req.n_ssids=!(i&8192);
		v.cqm=c;
		assert(ath11k_mac_roam_scan(&v,&req,&a)==(i==0));
		assert(a.scan_priority==(i?1:2) && a.adaptive_dwell_time_mode==(i?0:2));
	}
	v.is_up=vif.cfg.assoc=vif.station=ab.fw=ab.wmi_ab.svc_map=c.weak=true;
	c.pending=false; c.request=2; c.bssid[5]=1;
	v.cqm=c;
	req.flags=req.duration=0; req.n_ssids=1; req.ssids[0].ssid[1]='b';
	struct scan_req_params a={.scan_priority=1};
	assert(!ath11k_mac_roam_scan(&v,&req,&a));
	req.bssid[0]=2; req.bssid[5]=1;
	assert(!ath11k_mac_roam_scan(&v,&req,&a));
	req.bssid[5]=2;
	assert(ath11k_mac_roam_scan(&v,&req,&a) && !memcmp(a.bssid_list[0].addr,req.bssid,6));
}
#include "discovery.inc"
int main(void) { test_query();test_roam();test_discovery();test_wire();puts("NAN ABI, framing, cookies, duplicate/refusal and 16384 scan states + targeted BSSID OK");}
