#!/usr/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
umask 077

adsp_refuse() { printf 'Uke emergency USB: %s\n' "$*" >&2; return 1; }

boot_slot() {
    local word slot=''
    local -a words
    read -r -a words <<< "$1"
    for word in "${words[@]}"; do
        case $word in
            androidboot.slot_suffix=_a|androidboot.slot_suffix=_b)
                [[ -z $slot ]] || return 1
                slot=${word##*_};;
            androidboot.slot_suffix=*) return 1;;
        esac
    done
    printf '%s\n' "$slot"
}

bootconfig_slot() {
    local key value slot=''
    while IFS='=' read -r key value; do
        [[ ${key//[[:space:]]/} == androidboot.slot_suffix ]] || continue
        [[ -z $slot ]] || return 1
        case ${value//[[:space:]]/} in
            '"_a"') slot=a;;
            '"_b"') slot=b;;
            *) return 1;;
        esac
    done
    printf '%s\n' "$slot"
}

running_boot_slot() {
    local cmdline dt='' config='' selected chosen=/sys/firmware/devicetree/base/chosen/bootargs
    cmdline=$(boot_slot "$(< /proc/cmdline)") || return 1
    if [[ -r $chosen ]]; then
        dt=$(boot_slot "$(tr -d '\000' < "$chosen")") || return 1
    fi
    if [[ -r /proc/bootconfig ]]; then
        config=$(bootconfig_slot < /proc/bootconfig) || return 1
    fi
    selected=${cmdline:-${dt:-$config}}
    [[ ( -z $dt || $dt == "$selected" ) && ( -z $config || $config == "$selected" ) ]] || return 1
    printf '%s\n' "$selected"
}

modem_device() {
    local label=$1 metadata node selected='' dev major minor
    for metadata in /sys/class/block/*/uevent; do
        [[ -r $metadata ]] && grep -Fxq "PARTNAME=$label" "$metadata" || continue
        [[ -z $selected ]] || return 1
        selected=${metadata%/uevent}
    done
    [[ -n $selected ]] || return 1
    node=$(readlink -e "$selected") || return 1
    [[ $node == /sys/devices/platform/soc/1d84000.ufshc/*/block/*/* && -r $node/partition ]] || return 1
    [[ $(readlink -e /sys/devices/platform/soc/1d84000.ufshc/driver) == \
       /sys/bus/platform/drivers/ufshcd-qcom ]] || return 1
    dev=/dev/${node##*/}
    [[ -b $dev ]] || return 1
    read -r major minor < <(stat -Lc '%t %T' "$dev")
    [[ $((16#$major)):$((16#$minor)) == "$(< "$node/dev")" ]] || return 1
    printf '%s\n' "$dev"
}

# The existing Global list fixes the order. Pin each complete regional list
# as SHA-256 of 56 lines of "sha256 bytes filename\n" in that order.
# A different MDT never grants admission by itself.
adsp_profile() {
    local digest=$1 expected bytes layout
    case $digest in
        d8bf5e1f1c7795f766f22046c2d77f81f334d0035a9a494ae9d9c281bd2a6a59) # MI304
            expected=be80c720c6a1beaf1c8f19d93fcc53b4c5a69695180b5b0254a685c9b540f1a6
            bytes=25829350
            layout=25;;
        fbd43d83d2bf7fe2ac3e2a71265fdd6872d3cad703012929b7003d30479aea42) # MI305
            expected=e27fd22fcacb379396139cf5ebde487ccd230edb136585c8e01e7c549d50a825
            bytes=25829406
            layout=25;;
        4298cb68c798bd252fe4eaf211ed69209e3be471d918d01c5bc29abfc8768606) # IN306
            expected=e9edd3c45c8091f5afdeed11ea273e4ccc159588f4c4250b7b5e6aa3ad1adb87
            bytes=25829398
            layout=25;;
        2369230affe1b3bda24b150db9829d15c1a96f7bf39573f2a21910a92a915e2f) # CN306
            expected=99585f06a8935f15f3dbdba08980e3037abd3e7b857e6161b30193d13dbbb1f4
            bytes=25914870
            layout=25;;
        94a23ecad14118aeecd03025abd2f955bf090257937baa458b86345e389a79d6) # EU401
            expected=116e08f701aefacf0fe8241d367907c1ab9f918afbd1e01e8b980bdb8c42a9bf
            bytes=25545582
            layout=24;;
        03a802e54e029c4225026f20b8de9ab2d2a271a04d5802832679965ce74aa87c) # CN404
            expected=07f3f4db22c7cb604eca14d6f201f29ad85c71b227af29f389b751f51fe53956
            bytes=25593102
            layout=24;;
        7da23ea9574535887f336350cdfb621682fc259c0ce4f3b95a7925d44742a820) # CN405
            expected=b115b1806a05784163ecc7a2dfe8060182eda839173dcc47eae7f9604a52a123
            bytes=25593086
            layout=24;;
        *) return 1;;
    esac
    printf '%s %s %s\n' "$expected" "$bytes" "$layout"
}

stage_adsp() {
    local firmware=$1 output=$2 manifest=$3 name bytes hash source count=0 total=0
    local expected=${4:-} limit=${5:-25829350} layout=${6:-25} rows='' digest size
    local -A seen=()
    [[ $layout == 24 || $layout == 25 ]] || return 1
    while read -r hash bytes name; do
        [[ $hash =~ ^[a-f0-9]{64}$ && $bytes =~ ^[1-9][0-9]{0,7}$ &&
           $name =~ ^adsp(_dtb)?[.](mdt|b[0-9][0-9])$ ]] || return 1
        if [[ $layout == 24 && $name == adsp.b25 ]]; then name=adsp.b24; fi
        [[ ! ${seen[$name]+set} ]] || return 1
        seen[$name]=1
        source=$firmware/$name
        [[ -f $source && ! -L $source ]] || return 1
        size=$(stat -c %s "$source") || return 1
        [[ $size =~ ^[1-9][0-9]{0,7}$ ]] || return 1
        ((count+=1, total+=size))
        ((count <= 56 && total <= limit)) || return 1
        if [[ -n $output ]]; then
            [[ ! -e $output/$name && ! -L $output/$name ]] || return 1
            install -m644 -- "$source" "$output/$name" || return 1
            source=$output/$name
        fi
        digest=$(sha256sum < "$source") || return 1
        digest=${digest%% *}
        if [[ -z $expected ]]; then
            [[ $digest == "$hash" && $size == "$bytes" ]] || return 1
        fi
        rows+="$digest $size $name"$'\n'
    done < "$manifest" || return 1
    [[ $count == 56 && $total == "$limit" ]] || return 1
    if [[ -n $expected ]]; then
        digest=$(printf '%s' "$rows" | sha256sum) || return 1
        [[ ${digest%% *} == "$expected" ]] || return 1
    fi
}

select_adsp() {
    local directory=$1 output=$2 manifest=$3 required=${4:-} firmware digest expected limit layout
    [[ -f $manifest && ! -L $manifest ]] || return 1
    digest=$(sha256sum < "$manifest") || return 1
    [[ ${digest%% *} == be80c720c6a1beaf1c8f19d93fcc53b4c5a69695180b5b0254a685c9b540f1a6 ]] || return 1
    firmware=$directory/image
    [[ -d $firmware && ! -L $firmware ]] || return 1
    # Some OEM volumes use a subdirectory. Never merge two layouts.
    if [[ -d $firmware/adsp ]]; then
        [[ ! -L $firmware/adsp && ! -e $firmware/adsp.mdt ]] || return 1
        firmware=$firmware/adsp
    fi
    [[ -f $firmware/adsp.mdt && ! -L $firmware/adsp.mdt &&
       $(stat -c %s "$firmware/adsp.mdt") == 8044 ]] || return 1
    digest=$(sha256sum < "$firmware/adsp.mdt") || return 1
    digest=${digest%% *}
    [[ -z $required || $digest == "$required" ]] || return 1
    read -r expected limit layout < <(adsp_profile "$digest") || return 1
    stage_adsp "$firmware" "$output" "$manifest" "$expected" "$limit" "$layout" || return 1
    printf '%s\n' "$digest"
}

read_modem_adsp() (
    local device=$1 output=$2 manifest=$3 directory
    directory=$(mktemp -d /run/uke-emergency-modem.XXXXXXXX) || exit 1
    trap "rmdir -- '$directory'" EXIT
    mount -t vfat -o ro,nosuid,nodev,noexec,umask=0077 -- "$device" "$directory" || exit 1
    trap "umount -- '$directory'; rmdir -- '$directory'" EXIT
    select_adsp "$directory" "$output" "$manifest" "${4:-}" || exit 1
    umount -- "$directory" || exit 1
    trap "rmdir -- '$directory'" EXIT
)

main() {
    local manifest=/usr/libexec/senemos-uke/emergency-adsp.sha256
    local compatible=/sys/firmware/devicetree/base/compatible
    local slot device other staged state attempt required=''
    [[ -r $compatible ]] || return 0
    tr '\000' '\n' < "$compatible" | grep -Fxq xiaomi,uke || return 0
    tr '\000' '\n' < "$compatible" | grep -Fxq qcom,sm7675 || return 0
    [[ ! -e /sys/module/qcom_q6v5_pas ]] || return 0
    slot=$(running_boot_slot) || { adsp_refuse 'ambiguous boot slot'; return 1; }
    # When the bootloader omits the slot, both banks must carry the same admitted cohort.
    device=$(modem_device "modem_${slot:-a}") || { adsp_refuse 'selected physical modem partition unavailable'; return 1; }
    staged=$(mktemp -d /usr/lib/.uke-emergency-adsp.XXXXXXXX)
    trap "find '$staged' -depth -delete" EXIT
    if [[ -z $slot ]]; then
        other=$(modem_device modem_b) || { adsp_refuse 'boot slot is unknown and the second modem bank is unavailable'; return 1; }
        [[ $device != "$other" ]] && required=$(read_modem_adsp "$other" '' "$manifest") &&
            [[ $required =~ ^[a-f0-9]{64}$ ]] ||
            { adsp_refuse 'boot slot is unknown and the second modem bank does not match'; return 1; }
    fi
    read_modem_adsp "$device" "$staged" "$manifest" "$required" >/dev/null ||
        { adsp_refuse 'the selected OEM ADSP firmware could not be verified'; return 1; }
    [[ ! -L /usr/lib/firmware ]] || { adsp_refuse 'unexpected initramfs firmware path'; return 1; }
    [[ ! -L /usr/lib/firmware/updates ]] || { adsp_refuse 'unexpected initramfs firmware update path'; return 1; }
    mkdir -p /usr/lib/firmware
    chmod 755 "$staged"
    mv -T -- "$staged" /usr/lib/firmware/updates
    trap - EXIT
    # The initramfs install rule blocks every ordinary PAS modprobe until here.
    modprobe --ignore-install qcom_q6v5_pas
    for ((attempt=0; attempt<10; attempt++)); do
        for state in /sys/class/remoteproc/remoteproc*/state; do
            [[ -r $state && $(< "${state%/state}/name") == adsp ]] || continue
            [[ $(< "$state") == running && -d /sys/class/typec/port0 ]] || continue
            printf 'Uke emergency USB: ADSP and the Type-C port are ready\n'
            return 0
        done
        sleep 0.5
    done
    adsp_refuse 'ADSP or the Type-C port did not become ready'
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then main "$@"; fi
