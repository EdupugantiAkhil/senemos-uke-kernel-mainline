#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Replay the live controller capabilities against selected ARM64 source.
set -euo pipefail
tree=$(realpath -e "$1")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
usb=$tree/drivers/usb/dwc3
phy=$tree/drivers/phy/qualcomm/phy-qcom-qmp-ufs.c
cat > test.c <<'C'
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
typedef unsigned int u32;
enum { USB_DR_MODE_OTG=3, USB_SPEED_SUPER=5, USB_SSP_GEN_UNKNOWN=0,
       UFS_HS_G4=4, UFS_HS_G5=5 };
struct device_node {bool valid;};
static struct device_node port, phy;
static struct {struct device_node *of_node;} dev={&port};
struct dwc3 {
 typeof(dev) *dev;
 u32 ip, revision, dr_mode, num_usb3_ports, maximum_speed, max_ssp_rate;
 struct {u32 hwparams0, hwparams3;} hwparams;
};
struct of_phandle_args {struct device_node *np; int args_count, args[1];};
static int faults, refs;
static bool uke_gen2;
static bool of_device_is_compatible(struct device_node *n, const char *s)
{
 if(n==&port) return n->valid && !strcmp(s,"qcom,sm7675-dwc3-typec");
 return n==&phy && n->valid && !strcmp(s,"qcom,sm7675-qmp-usb3-dp-phy");
}
static bool of_machine_is_compatible(const char *s)
{
 return (!strcmp(s,"xiaomi,uke") && !(faults&1)) ||
        (!strcmp(s,"qcom,sm7675") && !(faults&2));
}
static bool of_property_read_bool(struct device_node *n,const char *s)
{ return n==&port && !strcmp(s,"usb-role-switch") && !(faults&4); }
static int of_parse_phandle_with_args(struct device_node *n,const char *p,
 const char *c, int idx, struct of_phandle_args *a)
{
 assert(n==&port && !strcmp(p,"phys") && !strcmp(c,"#phy-cells") && idx==1);
 if(faults&8) return -ENOENT;
 refs++; a->np=&phy; a->args_count=!(faults&16); a->args[0]=!!(faults&32);
 return 0;
}
static bool of_device_is_available(struct device_node *n) {return n==&phy && !(faults&64);}
static void of_node_put(struct device_node *n) {assert(n==&phy); refs--;}
C
grep -E '^#define (DWC31_IP[[:space:]]|DWC31_REVISION_190A|DWC3_GHWPARAMS0_MODE\(|DWC3_GHWPARAMS0_MODE_DRD|DWC3_GHWPARAMS3_SSPHY_IFC\(|DWC3_GHWPARAMS3_SSPHY_IFC_GEN2)' "$usb/core.h" >> test.c
sed -n '/^#define DWC3_IP_IS(/,+1p; /^#define DWC3_VER_IS(/,+1p' "$usb/core.h" >>test.c
grep '^#define QMP_USB43DP_USB3_PHY' "$tree/include/dt-bindings/phy/phy-qcom-qmp.h" >>test.c
sed -n '/^static bool dwc3_uke_gen2_allowed(/,/^}/p' "$usb/core.c" >>test.c
grep '^#define NUM_OVERLAY' "$phy" >> test.c
cat >> test.c <<'C'
struct qmp_ufs { u32 submode; };
struct gear { u32 max_gear; const int *pcs; };
struct qmp_phy_cfg { u32 max_supported_gear; struct gear tbls_hs_overlay[NUM_OVERLAY]; };
C
sed -n '/^static int qmp_ufs_get_gear_overlay(/,/^}/p' "$phy" >>test.c
for tab in sm7675_ufsphy_pcs sm7675_ufsphy_g4_pcs sm7675_ufsphy_hs_b_pcs;do
 printf "static const int %s[2] = {\n" "$tab" >> test.c
 sed -n "/^static const struct qmp_phy_init_tbl $tab\[\]/,/^};/p" "$phy" |
    sed -nE 's/.*(TX|RX)_HSGEAR_CAPABILITY, (0x[0-9a-f]+).*/\2,/p' >>test.c
 echo '};' >>test.c
done
echo 'static const struct qmp_phy_cfg cfg = {' >>test.c
sed -n '/^static const struct qmp_phy_cfg sm7675_ufsphy_cfg = {/,/^};/p' "$phy" |
 awk '/max_supported_gear/{print} /tbls_hs_overlay/{p=1} p && !/pcs_num/{print} /},/{p=0}' >> test.c
cat >>test.c <<'C'
};
int main(void)
{
 for (int i=0;i<262144;i++) {
  faults=i&127;
  port.valid=!(i&128); phy.valid=!(i&256); uke_gen2=!(i&512);
  struct dwc3 d={ &dev, 0x3331^(!!(i&1024)), 0x3139302a^(!!(i&2048)),
   i&4096?2:3, i&8192?2:1, i&16384?3:5, !!(i&32768),
   {0x4020400a^(!!(i&65536)),(i&131072)?0x10420085:0x10420086}};
  assert(dwc3_uke_gen2_allowed(&d)==(i==0)); assert(!refs);
 }
 for(int rate=0;rate<2;rate++) for(u32 req=1;req<=5;req++) {
  struct qmp_ufs q={req};
  int idx=qmp_ufs_get_gear_overlay(&q,&cfg);
  assert(idx>=0 && idx<NUM_OVERLAY);
  for(int j=0;j<2;j++) {
   int g=sm7675_ufsphy_pcs[j];
   assert(g==5);
   if(cfg.tbls_hs_overlay[idx].pcs) g=cfg.tbls_hs_overlay[idx].pcs[j];
   if(rate && sm7675_ufsphy_hs_b_pcs[j]) g=sm7675_ufsphy_hs_b_pcs[j];
   assert(g==(req==5?5:4));
  }
 }
 puts("PASS USB 262144 admission cases, UFS two rates x five requests x TX/RX");
}
C
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Werror -fsanitize=undefined -fno-sanitize-recover=all -c test.c
gcc -fsanitize=undefined test.o -o test
./test
combo=$tree/drivers/phy/qualcomm/phy-qcom-qmp-combo.c
cat >dp.c <<'C'
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
enum qmpphy_mode { QMPPHY_MODE_USB3_ONLY, QMPPHY_MODE_DP_ONLY, QMPPHY_MODE_USB3DP };
enum {TYPEC_MODE_USB2,TYPEC_MODE_USB3,TYPEC_STATE_MODAL,TYPEC_DP_STATE_C,
 TYPEC_DP_STATE_D,TYPEC_DP_STATE_E,TYPEC_DP_STATE_F, USB_TYPEC_DP_SID=0xff01};
struct alt { unsigned svid; };
struct typec_mux_state {struct alt *alt; unsigned mode;};
struct phy_configure_opts_dp {unsigned lanes, link_rate, voltage[4], pre[4], set_voltages;};
union phy_configure_opts {struct phy_configure_opts_dp dp;};
struct qmp_combo;
struct qmp_phy_cfg { void (*configure_dp_tx)(struct qmp_combo *); };
static struct qmp_phy_cfg sm7675_usb3dpphy_cfg;
struct phy {struct qmp_combo *q; unsigned width;};
struct qmp_combo {
 const struct qmp_phy_cfg *cfg;
 struct phy *dp_phy;
 enum qmpphy_mode qmpphy_mode;
 bool uke_dp_hbr3, uke_gdsc, dp_powered_on;
 int phy_mutex, uke_route_error;
 struct phy_configure_opts_dp dp_opts;
};
struct typec_mux_dev {struct qmp_combo *q;};
#define guard(x) (void)
#define dev_dbg(...) ((void)0)
#define phy_get_drvdata(p) ((p)->q)
#define typec_mux_get_drvdata(p) ((p)->q)
#define phy_get_bus_width(p) ((p)->width)
#define phy_set_bus_width(p,w) ((p)->width=(w))
#define qmp_combo_uke_reconfigure(p) (0)
#define of_machine_is_compatible(m) (!strcmp(m,"xiaomi,uke"))
C
sed -n '/^static int qmp_combo_dp_configure(/,/^}/p' "$combo" >> dp.c
sed -n '/^static int qmp_combo_typec_mux_set(/,/^\s*if (qmp->init_count) {/ { /if (qmp->init_count) {/!p; }' "$combo" >> dp.c
cat >>dp.c <<'C'
 (void)cfg;
 return -ENODEV;
}
int main(void)
{
 struct alt alt={USB_TYPEC_DP_SID};
 struct qmp_combo q={.cfg=&sm7675_usb3dpphy_cfg,.uke_gdsc=true};
 struct phy phy={&q,0};
 struct typec_mux_dev mux={&q};
 q.dp_phy=&phy;
 int total=0;
 for(unsigned m=TYPEC_DP_STATE_C;m<=TYPEC_DP_STATE_F;m++){
  struct typec_mux_state st={&alt,m};
  unsigned width=(m==TYPEC_DP_STATE_C||m==TYPEC_DP_STATE_E)?4:2;
  for(int twice=0;twice<2;twice++){
   assert(!qmp_combo_typec_mux_set(&mux,&st) && phy.width==width);
   for(int h=0;h<2;h++) for(unsigned lanes=1;lanes<=4;lanes++)
    for(int k=0;k<3;k++) {
     union phy_configure_opts o={.dp={.lanes=lanes,.link_rate=k==0?5400:k==1?8100:10000}};
     q.uke_dp_hbr3=h;
     int ok=lanes!=3 && lanes<=width && (!k||(h&&k==1));
     assert((qmp_combo_dp_configure(&phy,&o)==0)==ok);
     if(ok) assert(q.dp_opts.lanes==lanes && q.dp_opts.link_rate==o.dp.link_rate);
     o.dp.voltage[lanes-1]=3; o.dp.pre[lanes-1]=1;
     assert(qmp_combo_dp_configure(&phy,&o)<0);
     total+=2;
    }
  }
 }
 printf("PASS %d DP PHY route checks, including C/E HBR3 x4 and D/F x2\n",total);
}
C
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Werror -fsanitize=undefined -fno-sanitize-recover=all -c dp.c
gcc -fsanitize=undefined dp.o -o dp
./dp
