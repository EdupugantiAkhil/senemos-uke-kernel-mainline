#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# One cached snapshot. No role change, test traffic or clock requests.
set -euo pipefail
export LC_ALL=C
[[ $# == 1 && $1 == "$(uname -r)" && $(uname -m) == aarch64 ]] || exit 64
for dt in xiaomi,uke qcom,sm7675; do
    grep -zFxq "$dt" /proc/device-tree/compatible
done
shopt -s nullglob
printf 'release=%s\n' "$1"
policy=/sys/module/dwc3/parameters/uke_gen2
if [[ -e $policy ]]; then
    printf 'usb_gen2_request=%s\n' "$(cat "$policy")"
else
    echo usb_gen2_request=unavailable
fi
for u in /sys/class/udc/*; do
    # Connection state is independent of the controller ceiling.
    state=$(<"$u/state")
    speed=$(<"$u/current_speed")
    ceiling=$(<"$u/maximum_speed")
    [[ $state == "$(<"$u/state")" && $speed == "$(<"$u/current_speed")" ]] || exit 75
    printf 'udc_state=%s ceiling=%s negotiated=%s\n' "$state" "$ceiling" "$speed"
done
for u in /sys/bus/usb/devices/[0-9]*-[0-9]*; do
    # Exclude root hubs, interfaces and devices downstream of another hub.
    [[ ${u##*/} =~ ^[0-9]+-[0-9]+$ && -r $u/speed ]] || continue
    printf 'host_direct_peer_mbit_s=%s\n' "$(<"$u/speed")"
done
for f in /sys/bus/platform/devices/*/uke_route_state; do
    printf 'combo=%s\n' "$(<"$f")"
done
paths=(/sys/bus/platform/devices/*/power_info/max_gear_rx)
[[ ${#paths[@]} == 1 ]] || exit 66
ufs=${paths[0]%/*}
for key in max_gear_rx max_gear_tx gear rate lane mode link_state; do
    value=$(cat "$ufs/$key")
    printf 'ufs_%s=%s\n' "$key" "$value"
done
for f in /sys/bus/spi/devices/*/game_scan_millihz; do
    if rate=$(cat "$f" 2>/dev/null); then
        printf 'game_scan_millihz=%s\n' "$rate"
    else
        echo game_scan_millihz=unavailable
    fi
done
