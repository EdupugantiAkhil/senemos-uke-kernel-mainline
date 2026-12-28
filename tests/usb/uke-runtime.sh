#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the real decision and unwind paths with deterministic PM callbacks.
set -euo pipefail
src=${1:?Linux tree}/drivers/usb/dwc3/dwc3-qcom.c
tmp=$(mktemp -d)
trap 'rm -f "$tmp"/{test.c,test}; rmdir "$tmp"' EXIT
{
cat <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#define USB_ROLE_NONE 0
#define USB_ROLE_HOST 1
#define USB_ROLE_DEVICE 2
#define DWC3_GCTL_PRTCAP_DEVICE 3
#define DWC3_GCTL_PRTCAP_HOST 4
#define USB_DR_MODE_PERIPHERAL 5
#define DWC3_ERR_NONE 0
#define DWC3_EVENT_PENDING 1
#define READ_ONCE(x) (x)
#define smp_load_acquire(p) (*(p))
#define spin_lock_irqsave(l, f) ((f) = 0)
#define spin_unlock_irqrestore(l, f) ((void)(f))
#define dev_err_ratelimited(dev, ...) ((void)(dev))
struct event { unsigned flags; } ev;
struct dwc3 {
 int uke_role_error, uke_requested_role, desired_dr_role, current_dr_role;
 int uke_completed_role, xhci, err_state, pending_events, role_switch_default_mode;
 int num_usb2_ports, num_usb3_ports, usb2_generic_phy[1], usb3_generic_phy[1];
 int gadget_driver, connected, softconnect, pullups_connected, phy_teardown_status;
 struct event *ev_buf;
};
struct dwc3_qcom {
 struct dwc3 dwc;
 int current_role, num_ports, uke_typec, is_suspended;
};
struct device { int wake; struct dwc3_qcom q; };
#define dev_get_drvdata(d) (&(d)->q.dwc)
#define to_dwc3_qcom(d) ((struct dwc3_qcom *)(d))
#define device_may_wakeup(d) ((d)->wake)
static int fault, resumed, suspended, unwound;
static int dwc3_qcom_uke_prepare_wake(struct dwc3_qcom *q, bool wake)
{ assert(q && wake); return fault == 1 ? -EINVAL : 0; }
static void dwc3_qcom_uke_drop_wake(struct dwc3_qcom *q)
{ assert(q); unwound++; }
static int dwc3_runtime_suspend(struct dwc3 *d) {
 if (fault == 2) return -EIO;
 if (fault == 3) d->pending_events = 1;
 if (fault != 4) d->phy_teardown_status = 0;
 return 0;
}
static int dwc3_runtime_resume(struct dwc3 *d)
{ assert(d); resumed++; return 0; }
static int dwc3_qcom_suspend(struct dwc3_qcom *q, bool wake, bool inactive)
{ assert(wake && inactive == !!q->uke_typec); suspended++; return 0; }
C
sed -n -e '/^static bool dwc3_qcom_uke_runtime_ready(/,/^}/p' \
       -e '/^static bool dwc3_qcom_uke_phy_released(/,/^}/p' \
       -e '/^static int dwc3_qcom_runtime_suspend(/,/^}/p' "$src"
cat <<'C'
int main(void) {
 const struct device good={.wake=1,.q={.num_ports=1,.uke_typec=1,.dwc={
  .desired_dr_role=3,.current_dr_role=3,.uke_completed_role=2,
  .role_switch_default_mode=5,.ev_buf=&ev,.num_usb2_ports=1,.num_usb3_ports=1,
  .usb2_generic_phy={1},.usb3_generic_phy={1}}}};
 struct device d;
 #define BLOCK(field, v) do { d=good; d.field=v; assert(dwc3_qcom_runtime_suspend(&d)==-EBUSY); } while(0)
 BLOCK(wake,0); BLOCK(q.current_role,2); BLOCK(q.dwc.uke_role_error,-EIO);
 BLOCK(q.dwc.uke_completed_role,0); BLOCK(q.dwc.desired_dr_role,4);
 BLOCK(q.dwc.uke_requested_role,1); BLOCK(q.dwc.pending_events,1);
 BLOCK(q.dwc.connected,1); BLOCK(q.dwc.softconnect,1); BLOCK(q.dwc.pullups_connected,1);
 BLOCK(q.dwc.gadget_driver,1); BLOCK(q.dwc.usb3_generic_phy[0],0);
 BLOCK(q.dwc.ev_buf,NULL); BLOCK(q.dwc.xhci,1); BLOCK(q.dwc.err_state,1);
 ev.flags=1; BLOCK(q.num_ports,1); ev.flags=0;
 d=good; d.q.dwc.uke_requested_role=d.q.current_role=USB_ROLE_DEVICE;
 assert(dwc3_qcom_runtime_suspend(&d)==-EBUSY);
 d.q.dwc.desired_dr_role=d.q.dwc.current_dr_role=4;
 d.q.dwc.uke_requested_role=d.q.dwc.uke_completed_role=d.q.current_role=1;
 d.q.dwc.xhci=1; assert(dwc3_qcom_runtime_suspend(&d)==-EBUSY);
 for (fault=1;fault<=4;fault++) {
  d=good; assert(dwc3_qcom_runtime_suspend(&d)==(fault==2?-EIO:-EBUSY));
 }
 assert(!suspended && resumed==2 && unwound==1);
 d=good; fault=0; assert(!dwc3_qcom_runtime_suspend(&d) && suspended==1);
 d.q.uke_typec=0; d.wake=0; assert(!dwc3_qcom_runtime_suspend(&d) && suspended==2);
}
C
} >"$tmp/test.c"
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O2 "$tmp/test.c" -o "$tmp/test"
"$tmp/test"
echo 'Uke DWC3 detached, role, wake, failure and resume checks passed'
