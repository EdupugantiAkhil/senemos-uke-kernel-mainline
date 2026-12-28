#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
umask 077
here=$(dirname "$(realpath -e "$0")")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
release=7.4.0-44-senemos-development
kernel="Linux version $release (builder)"
pid='handing PID 1 to Linux (linux)'
switch='Reached target Switch Root'
login='fedora login:'
maintenance='Press Enter for system maintenance'
check() {
    local rc=0 actual expected=$1 code=$2
    shift 2
    printf '%s\n' "$@" >"$tmp/log"
    actual=$(bash "$here/pc-guest-verdict.sh" "$tmp/log" "$release") || rc=$?
    [[ $actual == "$expected" && $rc == "$code" ]]
}
check fedora-login 0 "$kernel" "$pid" "$switch" "$login"
check maintenance 2 "$maintenance"
check maintenance 2 "$kernel" "$pid" "$switch" "$login" "$maintenance"
check guest-fault 1 "$kernel" "$pid" "$switch" "$login" "Kernel panic"
check guest-fault 1 "$kernel" "Initramfs unpacking failed" "$maintenance"
check incomplete 3 "$kernel" "$pid" "$switch"
check incomplete 3 "Linux version 7.4.0-43-senemos-development " "$pid" "$switch" "$login"
check incomplete 3 "$kernel" "$switch" "$pid" "$login"
check incomplete 3 "$login"
check incomplete 3 "$kernel" "$pid" "$switch" "$kernel" "$pid" "$switch" "$login"
echo "Guest verdicts passed"
