#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
[[ $# == 1 && -s $1 ]]
awk '
/^(# )?CONFIG_[A-Za-z0-9_]+(=| is not set)/ {
    key=$0
    sub(/^# /,"",key)
    sub(/[ =].*/,"",key)
    if (FNR==NR) {
        wanted[key]=$0
        # Kconfig derives these NAT helpers from their conntrack modules.
        if (key ~ /^CONFIG_NF_CONNTRACK_(FTP|H323|IRC|PPTP|SIP|TFTP)$/) {
            sub(/_CONNTRACK_/, "_NAT_", key)
            wanted[key]=key "=m"
        }
        next
    }
    if (key in wanted && (seen[key]++ || $0 != wanted[key])) {
        print "Invalid or duplicate setting", key > "/dev/stderr"
        bad=1
    }
}
END {
    for (key in wanted) if (!(key in seen)) {
        print "Missing", key > "/dev/stderr"
        bad=1
    }
    exit bad || length(wanted)==0
}' "$here/../../../configs/features/uke-general.config" "$1"
for opt in MODULE_SIG_FORCE SECURITY_SELINUX SECURITY_PATH SECURITY_NETWORK SECURITY_LOCKDOWN_LSM \
           SECURITY_YAMA SECURITYFS INET_MPTCP_DIAG CFG80211_DEFAULT_PS; do
    grep -Fxq "CONFIG_$opt=y" "$1" || { echo "Missing $opt" >&2; exit 1; }
done
for opt in USB_F_MIDI2 SND_UMP USB_CONFIGFS ATH11K DRM_MSM SCSI_UFS_QCOM; do
    grep -Fxq "CONFIG_$opt=m" "$1" || { echo "Missing module $opt" >&2; exit 1; }
done
if grep -Eq '^CONFIG_CMDLINE="([^"]* )?(lsm|security)=' "$1"; then
    echo "Unexpected LSM override" >&2
    exit 1
fi
echo "PASS general Uke configuration"
