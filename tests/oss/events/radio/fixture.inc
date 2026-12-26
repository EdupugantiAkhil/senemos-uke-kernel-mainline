// SPDX-License-Identifier: GPL-2.0-only
#include <ctype.h>
#define __aligned(n) __attribute__((aligned(n)))
#define BIT_ULL(n) (1ULL<<(n))
#define GENMASK(h,l) (((1U<<((h)+1))-1)&~((1U<<(l))-1))
#define NAN_SOCIAL_MHZ 2437
static u16 get_unaligned_le16(const u8 *p) { u16 v; memcpy(&v,p,2); return v; }
static unsigned num_events;
static void ath11k_nan_notify(struct ath11k *ar,const u8 *msg,u16 len,u16 user_id)
{
 (void)ar;(void)msg;(void)len;(void)user_id;num_events++;
}
#define ALIGN(val,n) (((val)+(n)-1)&~((n)-1))
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define rcu_dereference(p) (p)
