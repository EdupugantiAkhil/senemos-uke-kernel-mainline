# SPDX-License-Identifier: GPL-2.0-only
# Input: time-in-seconds: xhci_TRACEPOINT: port 1-1: ... (filtered ftrace).
# A port reset is not an attachment. Do not count resets after the first U0.
function finish(disconnected) {
    if (!active) return
    printf "attachment=%d resets=%d status=%s irq_ms=%s read_ms=%s\n", active, resets,
           ready ? "U0" : (disconnected && resets ? "disconnected_before_U0" : "incomplete"),
           (irq && first ? sprintf("%.3f",1000*(irq-first)) : "-"),
           (ready && first ? sprintf("%.3f",1000*(ready-first)) : "-")
    active = 0
}
$1 ~ /^[0-9]+[.][0-9]+:$/ && $2 ~ /^xhci_(get_port_status|handle_port_status|portsc_writel):$/ &&
$3 == "port" && $4 == "1-1:" {
    t=$1+0
    if (t < previous) { bad=1; exit 2 }
    previous=t
    ccs=pr=ped=csc=u0=polling=0
    for (i=5; i<=NF; i++) {
        if ($i=="CCS") ccs=1
        if ($i=="CSC") csc=1
        if ($i=="PED") ped=1
        if ($i=="PR") pr=1
        if ($i=="Link=U0") u0=1
        if ($i=="Link=Polling") polling=1
    }
    if ($2=="xhci_handle_port_status:" && csc) {
        if (!ccs) { finish(1); next }
        if (!active && polling) {
            active=++events
            ready=first=irq=resets=0
        }
    }
    if (!active || ready || !ccs) next
    if ($2=="xhci_portsc_writel:" && pr) {
        if (!resets++) first=t
    }
    if (u0 && ped && first) {
        if ($2=="xhci_handle_port_status:" && !irq) irq=t
        if ($2=="xhci_get_port_status:") ready=t
    }
}
END {
    if (bad || !events) exit 2
    finish(0)
}
