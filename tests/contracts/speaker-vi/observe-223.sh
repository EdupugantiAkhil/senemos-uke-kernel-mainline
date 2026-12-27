#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# One read during an approved four-lane qualification stream. No playback.
# Verify the signed deployment, slot and recovery separately before using it.
set -euo pipefail
export LC_ALL=C
umask 077

control() {
    timeout -k 1s 3s amixer -c POCOPadX1 cget "iface=MIXER,name=$1" |
        sed -n 's/^ *: values=//p'
}

stream() {
    awk -F '[[:space:]]*:[[:space:]]*' -v pid="$owner" '
        $1 == "state" && $2 == "RUNNING" { active++ }
        $1 == "owner_pid" && $2 == pid { matched++ }
        $1 == "trigger_time" && $2 ~ /^[0-9]+\.[0-9]+$/ { trigger=$2; started++ }
        $1 == "hw_ptr" && $2 ~ /^[0-9]+$/ { pos=$2; ptr++ }
        END {
            if (active!=1 || matched!=1 || started!=1 || ptr!=1) exit 1
            print trigger, pos
        }' "$pcm"
}

check_speakers() {
    local name
    [[ $(control 'FS19xx Protection State') == 4 ]]
    [[ $(control 'Speaker Display Rotation') == 0 ]]
    [[ $(control 'FS19xx Factory R25 Separation') == 3 ]]
    [[ $(control 'FS19xx DSP Enable State') == 4 ]]
    [[ $(control 'FS19xx DSP R25 Match') == 2 ]]
    for name in TopLeft TopRight BottomLeft BottomRight; do
        [[ $(control "$name Digital Volume") == 223 ]]
        [[ $(control "$name Amplifier Status") == 1,578,0,223 ]]
        [[ $(control "$name Gain Qualification Status") == off,on,on,on ]]
        [[ $(control "$name Feedback Converter Status") == on,on,on,on ]]
    done
}

observe() {
    local before after epoch receipt
    before=$(stream)
    epoch=$(<"$dsp")
    [[ $epoch =~ ^attempts=([1-9][0-9]*)\ prepared=([1-9][0-9]*)\ failed=0\ running=1\ vi_map_ack=1\ tx_ack=1\ rx_ack=1\ last_error=0$ ]]
    [[ ${BASH_REMATCH[1]} == "${BASH_REMATCH[2]}" ]]
    check_speakers
    [[ $(<"$dsp") == "$epoch" ]]
    receipt=$(timeout -k 1s 8s cat "$observer")
    check_speakers
    after=$(stream)
    [[ $(<"$dsp") == "$epoch" && ${before% *} == "${after% *}" ]]
    (( 10#${after##* } > 10#${before##* } ))
    [[ $receipt == 'frames 240'$'\n''moments-v1 '* ]]
    printf '%s\n' "$receipt"
}

main() {
    [[ $# == 2 && $EUID == 0 && $1 =~ ^7\.4\.[0-9]+-[0-9]+-senemos-development$ ]]
    [[ $(uname -m) == aarch64 && $(uname -r) == "$1" && $2 =~ ^[1-9][0-9]*$ ]]
    owner=$2
    [[ $(</proc/"$owner"/comm) == aplay ]]
    local board config
    board=$(tr '\0' '\n' </sys/firmware/devicetree/base/compatible)
    grep -Fxq 'xiaomi,uke' <<<"$board"
    grep -Fxq 'qcom,sm7675' <<<"$board"
    config=$(zcat /proc/config.gz)
    grep -Fxq 'CONFIG_SND_SOC_FS19XX_UKE_UNIT_CAL=y' <<<"$config"
    grep -Fxq 'CONFIG_SND_SOC_FS19XX_UKE_VI_DIAGNOSTIC=y' <<<"$config"
    grep -Fxq '# CONFIG_SND_SOC_FS19XX_UKE_QUALIFIED_GAIN is not set' <<<"$config"
    pcm=/proc/asound/POCOPadX1/pcm1p/sub0/status
    observer=/sys/kernel/debug/q6apm_uke/vi_moments
    dsp=$(find /sys/devices -name fs19xx_dsp -type f)
    [[ -r $pcm && -r $observer && -r $dsp ]]
    observe
}
main "$@"
