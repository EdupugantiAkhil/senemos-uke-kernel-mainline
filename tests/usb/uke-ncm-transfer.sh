#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run on the Linux PC after the tablet's boot/slot and health checks.
# Use an existing, isolated Uke Ethernet session with the tablet key pinned.
# No address changes, listeners, temporary payloads, or forwarded credentials.
set -euo pipefail
export LC_ALL=C
if (( $# != 7 )); then
    echo "Usage: $0 PC_INTERFACE TABLET_LINK_LOCAL USER SSH_PORT HOST_KEY_ALIAS KNOWN_HOSTS EXPECTED_KERNEL" >&2
    exit 64
fi
nic=$1 peer=$2 user=$3 port=$4 alias_name=$5 keys=$6 release=$7
[[ $nic =~ ^[a-zA-Z0-9][a-zA-Z0-9_.-]{0,14}$ && $user =~ ^[a-zA-Z0-9_][a-zA-Z0-9_.-]*$ ]]
[[ $port =~ ^[1-9][0-9]{0,4}$ && $port -le 65535 && -s $keys && -f $keys && $keys == /* && $keys != *[[:space:]%]* ]]
[[ $alias_name =~ ^[[:alnum:].:_-]+$ || $alias_name =~ ^\[[[:alnum:].:_-]+\]:[0-9]+$ ]]
[[ $release =~ ^[0-9][a-zA-Z0-9.+_-]+$ ]]
[[ $peer =~ ^169\.254\.([1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})$ ]]
(( BASH_REMATCH[1] < 255 && BASH_REMATCH[2] < 256 ))
network=/sys/class/net/$nic
usb=$(realpath -e "$network/device/..")
check_link() {
    [[ $(basename "$(realpath -e "$network/device/driver")") == cdc_ncm ]] || return 1
    [[ $(realpath -e "$network/device/..") == "$usb" ]] || return 1
    [[ $(<"$usb/idVendor") == 1d6b && $(<"$usb/idProduct") == 0104 ]] || return 1
    [[ $(<"$usb/product") == "POCO Pad X1 Linux" || $(<"$usb/product") == "Uke Linux" ]] || return 1
    [[ $(<"$network/carrier") == 1 ]] || return 1
    local route
    route=$(ip -4 route get "$peer") || return 1
    [[ $route == "$peer dev $nic "* && $route == *" src 169.254."* ]] || return 1
    printf '%s\n' "$(<"$network/ifindex") $(<"$network/carrier_changes") $(<"$usb/devnum") $(<"$usb/speed")"
}
counters() {
    local key
    for key in rx_errors tx_errors rx_dropped tx_dropped;do
        cat "$network/statistics/$key"
    done
}
initial=$(check_link) || exit 66
before=$(counters)
client=(timeout -k 3 35 ssh -F /dev/null -T -a -x -4 -B "$nic" -o StrictHostKeyChecking=yes
    -o "HostKeyAlias=$alias_name" -o "UserKnownHostsFile=$keys" -o GlobalKnownHostsFile=/dev/null
    -o ClearAllForwardings=yes -o Compression=no -o ConnectTimeout=6 -o NumberOfPasswordPrompts=1
    -p "$port" -l "$user" -- "$peer")
check="test \"\$(uname -m)\" = aarch64 && test \"\$(uname -r)\" = '$release' &&
       grep -zFxq xiaomi,uke /proc/device-tree/compatible &&
       grep -zFxq qcom,sm7675 /proc/device-tree/compatible"
boot=$("${client[@]}" "$check && cat /proc/sys/kernel/random/boot_id" </dev/null)
[[ $boot =~ ^[a-f0-9-]{36}$ ]]
check+=" && test \"\$(cat /proc/sys/kernel/random/boot_id)\" = '$boot'"
bytes=268435456
expected=$(head -c "$bytes" /dev/zero | sha256sum)
echo "USB speed $(<"$usb/speed") Mbit/s, 256 MiB per direction, SSH and SHA-256 included"
for direction in pc-to-tablet tablet-to-pc;do
    [[ $(check_link) == "$initial" ]]
    start=$(date +%s%N)
    if [[ $direction == pc-to-tablet ]];then
        result=$(head -c "$bytes" /dev/zero | "${client[@]}" "$check && exec sha256sum")
    else
        result=$("${client[@]}" "$check && exec head -c $bytes /dev/zero" </dev/null | sha256sum)
    fi
    elapsed=$(( $(date +%s%N) - start ))
    [[ $elapsed -gt 0 && $result == "$expected" && $(check_link) == "$initial" ]]
    [[ $(counters) == "$before" ]] || { echo "Errors or drops changed on the PC" >&2; exit 1; }
    awk -v d="$direction" -v n="$bytes" -v t="$elapsed" 'BEGIN {
        printf "%s %.3f MB/s %.3f Mbit/s, SHA-256 matched\n", d, n*1000/t, n*8000/t
    }'
done
