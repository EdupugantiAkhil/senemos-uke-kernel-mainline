#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
src=${1:?Linux tree}/drivers/net/wireless/ath/ath11k/wmi.c
tmp=$(mktemp -d)
trap 'rm -f "$tmp"/{test.c,test}; rmdir "$tmp"' EXIT
{
cat <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
typedef unsigned char u8;
struct ath11k { int state_11d, completed_11d_scan; };
struct ath11k_pdev { struct ath11k *ar; };
struct ath11k_base { int hw_rev, num_radios; struct ath11k_pdev pdevs[2]; u8 new_alpha2[3]; };
struct sk_buff { int empty; };
struct wmi_11d_new_cc_ev { u8 new_alpha2[4]; } event;
static const void *tlv[1];
static int board, queued;
#define ATH11K_HW_WCN6750_HW10 1
#define of_machine_is_compatible(s) (board && !strcmp(s,"xiaomi,uke"))
#define WMI_TAG_11D_NEW_COUNTRY_EVENT 0
#define ATH11K_11D_IDLE 0
#define ath11k_wmi_tlv_parse_alloc(a, s, g) ((s)->empty ? NULL : tlv)
#define IS_ERR(p) (!(p))
#define PTR_ERR(p) (-EINVAL)
#define ath11k_warn(...) ((void)0)
#define ath11k_dbg(...) ((void)0)
#define spin_lock_bh(l) ((void)0)
#define spin_unlock_bh(l) ((void)0)
#define kfree(p) ((void)0)
#define complete(p) (++*(p))
#define queue_work(...) (++queued)
C
sed -n -e '/^static bool ath11k_11d_world_result(/,/^}/p' \
       -e '/^static int ath11k_reg_11d_new_cc_event(/,/^}/p' "$src"
cat <<'C'
int main(void) {
 struct ath11k r[2]={{1,0},{1,0}};
 struct ath11k_base a={1,2,{{r},{r+1}},"TR"};
 struct sk_buff s={0};
 assert(ath11k_reg_11d_new_cc_event(&a,&s)==-EPROTO);
 tlv[0]=&event; board=1;
 memcpy(event.new_alpha2,"00",2);
 assert(!ath11k_reg_11d_new_cc_event(&a,&s));
 assert(!queued && !memcmp(a.new_alpha2,"TR",2));
 for (int i=0;i<2;i++) assert(!r[i].state_11d && r[i].completed_11d_scan==1);
 for (int x='A';x<='Z';x++) for(int y='A';y<='Z';y++) {
  event.new_alpha2[0]=x; event.new_alpha2[1]=y;
  assert(!ath11k_reg_11d_new_cc_event(&a,&s));
  assert(!memcmp(a.new_alpha2,event.new_alpha2,2));
 }
 assert(queued==676);
 memcpy(event.new_alpha2,"00",2); board=0;
 assert(!ath11k_reg_11d_new_cc_event(&a,&s) && queued==677);
 board=1; a.hw_rev=2;
 assert(!ath11k_reg_11d_new_cc_event(&a,&s) && queued==678);
}
C
} >"$tmp/test.c"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror "$tmp/test.c" -o "$tmp/test"
"$tmp/test"
echo 'Uke 11d completion, world, 676 letter pairs and platform boundaries passed'
