// SPDX-License-Identifier: GPL-2.0-only
static void test_discovery(void)
{
 struct ath11k ar={.nan={.name_max=20,.info_max=4,.active=true,.owner=99,.lock=1,.expected=NAN_ENABLED,.transaction=3}};
 struct ath11k_nan *n=&ar.nan;
 u8 enable[]={0x61,1,33,0,0,0,1,0,15,16,2,0,0,0,16,16,2,0,255,255,14,16,1,0,100,35,16,4,0,0x85,9,0,0};
 for (size_t i=0;i<sizeof(enable);i++) assert(!ath11k_nan_valid_enable(enable,i));
 assert(ath11k_nan_valid_enable(enable,33));
 enable[24]=1; assert(!ath11k_nan_valid_enable(enable,33));enable[24]=90;
 enable[29]++;assert(!ath11k_nan_valid_enable(enable,33));
 u8 svc[]={0x31,0,30,0,255,255,2,0,60,0,1,0,1,0,0,0,0,0,4,0,'t','e','s','t',4,0,2,0,'o','k'};
 for (size_t i=0;i<=sizeof(svc);i++)
  assert(ath11k_nan_valid_service(n,svc,i,NAN_PUBLISH)==(i==24 || i==30));
 assert(ath11k_nan_valid_service(n,svc,30,NAN_SUBSCRIBE));
 svc[12]=2;assert(!ath11k_nan_valid_service(n,svc,30,NAN_SUBSCRIBE));
 svc[12]=32;assert(!ath11k_nan_valid_service(n,svc,30,NAN_PUBLISH));
 svc[12]=0;svc[20]=' ';assert(!ath11k_nan_valid_service(n,svc,30,NAN_PUBLISH));
 svc[20]='u';svc[8]=0;assert(!ath11k_nan_valid_service(n,svc,30,NAN_PUBLISH));
 u8 reply[]={0x71,1,12,0,0,0,4,0,0,0,0,0};
 u32 info[]={0x02fd000c,0,0,1};
 ath11k_nan_receive(&ar,reply,12,(void*)info);
 assert(!num_events && n->expected==NAN_ENABLED);
 reply[6]=3;
 ath11k_nan_receive(&ar,reply,12,NULL);
 assert(!num_events && n->result==-EPROTO);
 n->expected=NAN_ENABLED;ar.allocated_vdev_map=2;
 ath11k_nan_receive(&ar,reply,12,(void*)info);
 assert(!num_events && n->result==-EPROTO);
 n->expected=NAN_ENABLED;ar.allocated_vdev_map=1;
 ath11k_nan_receive(&ar,reply,12,(void*)info);
 assert(num_events==1 && !n->result && n->active);
 n->expected=NAN_SUBSCRIBED;reply[0]=0xa1;reply[1]=0;reply[4]=7;
 ath11k_nan_receive(&ar,reply,12,NULL);ath11k_nan_receive(&ar,reply,12,NULL);
 assert(num_events==2 && n->role==NAN_SUBSCRIBE && n->handle==7);
 u8 match[]={0xd1,0,26,0,7,0,0,0,0,0,0,0,1,0,0,0,2,32,6,0,2,3,4,5,6,7};
 for (unsigned i=8;i<26;i++) ath11k_nan_receive(&ar,match,i,NULL);
 assert(num_events==2);
 ath11k_nan_receive(&ar,match,26,NULL);
 assert(num_events==3);
 match[4]=9;ath11k_nan_receive(&ar,match,26,NULL);
 match[4]=7;match[20]=1;ath11k_nan_receive(&ar,match,26,NULL);
 assert(num_events==3);
 n->expected=NAN_SUBSCRIBE_CANCELLED;reply[0]=0xc1;
 ath11k_nan_receive(&ar,reply,12,NULL);
 assert(num_events==4 && !n->role);
 n->expected=NAN_DISABLED;n->stopping=true;reply[0]=0x91;reply[1]=1;
 ath11k_nan_receive(&ar,reply,12,NULL);
 assert(n->active && n->expected==NAN_DISABLED);
 reply[0]=0xa1;ath11k_nan_receive(&ar,reply,12,NULL);
 assert(!n->active && !n->owner && !n->expected && !n->result);
 unsigned old=num_events;
 ath11k_nan_receive(&ar,reply,12,NULL);
 assert(num_events==old);
 puts("NAN enable, service names, bounds, refusal, vdev collision, match, cancellation and final disable OK");
}
static void test_wire(void)
{
 struct ath11k ar={.nan={.active=true,.owner=99,.expected=NAN_ENABLED,.transaction=3}};
 struct ath11k_pdev p={.ar=&ar};
 struct ath11k_base ab={.pdevs_active={&p}};
 const unsigned old=num_events;
 u32 wire[]={0x01020004,12,0x11000c,0x000c0171,0x00030000,0,0x00120010,0x02fd000c,0,0,1};
 struct sk_buff skb={.data=(void*)wire,.len=sizeof(wire)};
 for (unsigned i=0;i<sizeof(wire);i++) {
  u8 *p=malloc(i+1); memcpy(p+1,wire,i);
  skb.len=i; skb.data=p+1;
  ar.nan.expected=NAN_ENABLED;
  ath11k_nan_event(&ab,&skb);
  assert(num_events==old);
  free(p);
 }
 skb.len=sizeof(wire);skb.data=(void*)wire;
 ar.nan.expected=NAN_ENABLED;
 skb.nonlin=true;
 ath11k_nan_event(&ab,&skb); assert(num_events==old);
 skb.nonlin=false;
 ath11k_nan_event(&ab,&skb); assert(num_events==old+1);
 puts("Unaligned and truncated WMI NAN event frames, nonlinear rejection and complete enable info OK");
}
