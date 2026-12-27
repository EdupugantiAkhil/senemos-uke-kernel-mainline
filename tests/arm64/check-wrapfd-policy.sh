#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Check a compiled Fedora targeted policy offline. Do not load it on the host.
set -euo pipefail
export LC_ALL=C
umask 077
input=$(realpath -e "${1:?compiled desktop policy}")
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
checkpolicy -M -b -C -o "$work/policy.cil" "$input" >"$work/log"
test "$(grep -cE '^\(typetransition .* anon_inode "\[wrapfd\]" ' "$work/policy.cil")" = 1
grep -Fxq '(typetransition unconfined_t unconfined_t anon_inode "[wrapfd]" uke_wrapfd_t)' "$work/policy.cil"

decision() {
    local source=$1 target=$2 expected=$3
    local -a ids
    printf '2\n%s\n2\n%s\nq\n' "$source" "$target" >"$work/contexts"
    checkpolicy -M -b -d "$input" <"$work/contexts" >"$work/result"
    mapfile -t ids < <(awk '$1=="sid" && NF==2 && $2~/^[0-9]+$/ {print $2}' "$work/result")
    test "${#ids[@]}" = 2
    sed -i '$d' "$work/contexts"
    printf '0\n%s\n%s\nanon_inode\nq\n' "${ids[0]}" "${ids[1]}" >>"$work/contexts"
    checkpolicy -M -b -d "$input" <"$work/contexts" >"$work/result"
    grep -Fxq "allowed { $expected}" "$work/result"
}
dst=unconfined_u:object_r:uke_wrapfd_t:s0
client=unconfined_u:unconfined_r:unconfined_t:s0-s0:c0.c1023
decision "$client" "$dst" 'ioctl read write create getattr map '
decision "$client" unconfined_u:object_r:unconfined_t:s0 ''
decision system_u:system_r:kernel_t:s0 "$dst" ''
decision system_u:system_r:init_t:s0 "$dst" ''
decision user_u:user_r:user_t:s0 "$dst" ''
echo "PASS named WrapFD transition, six client permissions and unrelated denials"
