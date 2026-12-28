#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
umask 077
here=$(cd "$(dirname "$0")" && pwd)
appnodes=0
general=0
profiles=0
case ${2:-} in
    --appnodes) appnodes=1 ;;
    --general) general=1 ;;
    --usb-profiles) profiles=1 ;;
    "") ;;
    *) exit 2 ;;
esac
image_dir=$(realpath -e "$1")
release=$(<"$image_dir/kernel.release")
[[ $release =~ ^7\.4\.[0-9]+-uke-local$ ]]
test -s "$image_dir/Image"
test -s "$image_dir/modules.tar.zst"
awk '/^MemAvailable:/{exit ($2 < 4*1024*1024)}' /proc/meminfo
df -Pk /tmp | awk 'NR==2{exit ($4<2*1024*1024)}'
work=$(mktemp -d /tmp/uke-msm-arm64.XXXXXXXX)
trap 'cd /; find "$work" -xdev -depth -delete' EXIT
cd "$work"
mkdir -p root/sbin
tar --zstd -tf "$image_dir/modules.tar.zst" > module-paths
declare -A path_by_name seen
while IFS= read -r path; do
    name=${path##*/}
    name=${name%.ko}
    path_by_name[${name//-/_}]=$path
done < <(awk '/\.ko$/' module-paths)
need_module() {
    local name=${1//-/_} path child deps
    [[ ! ${seen[$name]+loaded} ]] || return 0
    path=${path_by_name[$name]}
    if [[ ! -f $path ]]; then
        tar --zstd -xf "$image_dir/modules.tar.zst" "$path"
    fi
    [[ $(modinfo -F vermagic "$path") == "$release "* && -n $(modinfo -F signer "$path") ]]
    seen[$name]=1
    deps=$(modinfo -F depends "$path")
    for child in ${deps//,/ }; do
        need_module "$child"
    done
    install -m 600 "$path" "root/$name.ko"
    printf '"/%s.ko",\n' "$name" >> modules.inc
}
need_module msm
need_module snd-soc-fs19xx
for item in qcom_stats llcc-qcom qcom-sm7675-llcc-pmu ufs-qcom phy-qcom-qmp-ufs dispcc-sm8550 snd-compress snd-soc-hdmi-codec q6apm-dai q6apm-lpass-dais q6prm q6prm-clocks snd-soc-qcom-sdw snd-soc-lpass-rx-macro snd-soc-lpass-wsa-macro snd-soc-lpass-tx-macro snd-soc-lpass-va-macro fastrpc i2c-qcom-cci i2c-qcom-geni ir-spi phy-qcom-qmp-combo typec_ucsi ucsi_glink wcd939x-uke-typec snd-soc-wcd939x-sdw pinctrl-lpass-lpi pinctrl-palawan-lpass-lpi soundwire-qcom uke-audio-card qcom-iris sm7675-eva snd-q6apm hci_uart qcom_q6v5_pas;do need_module "$item";done
extra=()
if ((general)); then
    bash "$here/check-general.sh" "$image_dir/config"
    bash "$here/../../../../tools/build/verify-image-config.sh" "$image_dir/Image" "$image_dir/config"
    for item in nls_utf8 cifs isofs udf wacom sch_cake ipvlan vxlan usb_f_midi2 ath11k; do
        need_module "$item"
    done
    # NetworkManager requests these helpers only when starting IPv4 sharing.
    for protocol in ftp irc sip tftp pptp h323; do
        need_module "nf_nat_$protocol"
        [[ -e root/nf_conntrack_$protocol.ko ]]
    done
    need_module nt36532-uke-touch
    modinfo -F parmtype root/nt36532_uke_touch.ko | grep -Fx "reuse_scan_page:bool" > /dev/null
    modinfo -F alias root/wacom.ko | grep -i 'v0000056a' >/dev/null
    echo "PASS Wacom HID alias"
    cp "$here/vm-general.c" .
    mkdir -p root/{dev,proc,security,config,mnt}
    if [[ -n ${UKE_ISO_FIXTURE:-} ]]; then
        [[ -f $UKE_ISO_FIXTURE && $(stat -Lc%s "$UKE_ISO_FIXTURE") -le 8388608 ]]
        cp "$UKE_ISO_FIXTURE" root/test.iso
    else
        mkdir iso
        printf UKE > iso/test.txt
        genisoimage -quiet -R -o root/test.iso iso
    fi
    mkudffs --new-file --blocksize=2048 --media-type=hd --label=UKE root/test.udf 4096 >/dev/null
fi
if ((appnodes)); then
    need_module dwc3-qcom
    modinfo -F parmtype root/dwc3.ko | grep -Fx 'uke_gen2:bool' > /dev/null
    for item in ch341 pl2303 ftdi_sio cp210x cdc_wdm cdc_mbim qmi_wwan usblp \
        snd_usb_audio snd_seq_ump_client sr_mod usbmon vkms qaic v4l2loopback uvcvideo \
        ppp_async ppp_synctty ppp_deflate bsd_comp pppoe l2tp_ppp uke_ssc qcom_battmgr; do
        need_module "$item"
    done
    cp "$here/vm-appnodes.c" .
    bash "$here/check-appnodes.sh" "$image_dir/config"
    check_alias() {
        modinfo -F alias "root/$1.ko" | grep -E "$2" > /dev/null ||
            { echo "Missing alias for $1" >&2; exit 1; }
    }
    check_alias ch341 '^usb:v1A86p7523'
    check_alias pl2303 '^usb:v067Bp2303'
    check_alias cdc_wdm '^usb:.*ic02isc09'
    check_alias cdc_mbim '^usb:.*ic02isc0E'
    check_alias qmi_wwan '^usb:'
    check_alias usblp '^usb:'
    check_alias sr_mod '^scsi:t-0x05'
    check_alias qaic '^pci:v000017CB'
    check_alias snd_usb_audio '^usb:'
    check_alias uvcvideo '^usb:'
    echo "PASS hotplug aliases"
    mkdir -p root/dev
    truncate -s 2M cd.raw
    extra=(-device qemu-xhci,id=xhci -chardev null,id=serialtest
           -device usb-serial,id=adapter,chardev=serialtest,always-plugged=on
           -drive if=none,media=cdrom,id=cd,format=raw,file=cd.raw,readonly=on
           -device usb-storage,drive=cd -qmp stdio)
fi
if ((profiles)); then
    need_module usb_f_acm
    need_module usb_f_fs
    need_module usb_f_uvc
    cp "$here/vm-usb-profiles.c" .
fi
wc -l modules.inc
cat > init.c <<'C'
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <unistd.h>

static const char *const modules[] = {
#include "modules.inc"
};

#if APPNODES
#include "vm-appnodes.c"
#elif GENERAL
#include "vm-general.c"
#elif PROFILES
#include "vm-usb-profiles.c"
#endif

static int check_ufs_option(void)
{
    const char path[] = "/sys-ufs/module/ufs_qcom/parameters/uke_esi";
    struct stat st;
    char value[4];
    int fd;

    if (mkdir("/sys-ufs", 0700) ||
        mount("none", "/sys-ufs", "sysfs", MS_NOSUID | MS_NOEXEC | MS_NODEV | MS_RDONLY, NULL))
        return -1;
    fd = open(path, O_RDONLY);
    if (fd < 0 || fstat(fd, &st) || (st.st_mode & 0777) != 0444 ||
        read(fd, value, sizeof(value)) != 2 ||
        memcmp(value, PROFILES ? "Y\n" : "N\n", 2) || close(fd))
        return -1;
    if (umount("/sys-ufs") || rmdir("/sys-ufs"))
        return -1;
    printf("PASS UFS ESI read-only probe parameter %c\n", value[0]);
    return 0;
}

int main(void)
{
    struct utsname info;
    if (uname(&info) < 0)
        goto fail;
    printf("Booted %s on %s\n", info.release, info.machine);
    for (unsigned int i = 0; i < sizeof(modules) / sizeof(modules[0]); i++) {
        const char *opts = "";
#if PROFILES
        if (!strcmp(modules[i], "/ufs_qcom.ko"))
            opts = "uke_esi=1";
        if (!strcmp(modules[i], "/msm.ko"))
            opts = "a732_ifpc_trial=0 o82_hdr10_trial=1 cliffs_wb_dnsc=1 o82_live_render_size=1 dp_dsc_adaptive_bpp=1 dp_mst_dsc_adaptive_bpp=0";
#endif
#if APPNODES
        if (!strcmp(modules[i], "/v4l2loopback.ko"))
            opts = "exclusive_caps=1";
#endif
        int fd = open(modules[i], O_RDONLY);
        if (fd < 0 || syscall(SYS_finit_module, fd, opts, 0) < 0) {
            perror(modules[i]);
            goto fail;
        }
        close(fd);
        if (!strcmp(modules[i], "/ufs_qcom.ko") && check_ufs_option()) {
            puts("FAIL UFS ESI probe parameter");
            goto fail;
        }
        printf("Loaded %s\n", modules[i]);
    }
#if APPNODES
    if (appnodes())
        goto fail;
#elif GENERAL
    if (general())
        goto fail;
#elif PROFILES
    if (usb_profiles())
        goto fail;
#endif
    puts("PASS ARM64 kernel and selected signed driver modules");
    goto shutdown;
fail:
    puts("FAIL ARM64 MSM smoke test");
shutdown:
    fflush(stdout);
    reboot(RB_POWER_OFF);
    return 1;
}
C
clang --target=aarch64-redhat-linux --sysroot="$SENEMOS_ARM64_ROOT" -fuse-ld=lld \
    -static -Wall -Wextra -Werror -O2 -DAPPNODES="$appnodes" -DGENERAL="$general" -DPROFILES="$profiles" init.c -o root/sbin/init
truncate -s 224M system.raw
sfdisk -q --sector-size 4096 system.raw <<'GPT'
label: gpt
unit: sectors

start=256, size=49152, name="linux"
GPT
mke2fs -q -F -t ext4 -L UKE_LINUX -b 4096 -E offset=1048576 -d root system.raw 49152
qemu=$SENEMOS_VM_ROOT
run_vm() {
env TMPDIR="$work" LD_LIBRARY_PATH="$qemu/usr/lib64" timeout -k 3s 75s \
    "$qemu/usr/bin/qemu-system-aarch64" -L "$qemu/usr/share/qemu" \
    -machine virt,dtb-randomness=off -cpu max -smp 2 -m 1024 -display none -serial file:serial.log \
    -monitor none -nic none -no-reboot -kernel "$image_dir/Image" \
    -dtb "$SENEMOS_VM_FEDORA_DTB" -append 'bootconfig console=ttyAMA0' \
    -drive if=none,id=qa,format=raw,file=system.raw \
    -device virtio-blk-device,drive=qa,logical_block_size=4096,physical_block_size=4096,serial=UKE-STORAGE-ROOT \
    "${extra[@]}"
}
if ((appnodes)); then
    mkfifo qmp
    exec 8<>qmp
    run_vm <qmp >replies 8>&- &
    pid=$!
    echo '{"execute":"qmp_capabilities"}' >&8
    for action in REMOVE INSERT; do
        for ((attempt=0;attempt<700;attempt++)); do
            if grep -aqF "$action SERIAL" serial.log 2>/dev/null; then
                if [[ $action == REMOVE ]]; then
                    echo '{"execute":"device_del","arguments":{"id":"adapter"}}' >&8
                else
                    echo '{"execute":"device_add","arguments":{"driver":"usb-serial","id":"adapter","chardev":"serialtest","always-plugged":true}}' >&8
                fi
                break
            fi
            kill -0 "$pid" 2>/dev/null || break
            sleep .1
        done
    done
    wait "$pid" || { tail -60 serial.log; exit 1; }
    cat replies
    if grep -q '"error"' replies; then exit 1; fi
    grep -aF 'PASS ' serial.log || :
else
    run_vm </dev/null || { tail -55 serial.log; exit 1; }
fi
if ((general)); then
    grep -aF "PASS " serial.log || :
    grep -aqF "PASS UFS ESI read-only probe parameter N" serial.log
    grep -aqF "PASS CAKE root qdisc" serial.log || { tail -45 serial.log; exit 1; }
fi
if ((profiles)); then
    grep -aF "PASS UFS ESI read-only probe parameter Y" serial.log
    grep -aF "PASS USB profiles" serial.log || { tail -40 serial.log; exit 1; }
    grep -aF "PASS MSM display and GPU parameter readback" serial.log
    grep -aF "PASS UVC configfs" serial.log
    test "$(grep -acF "PASS UVC configfs" serial.log)" = 5
fi
grep -aF "Loaded /" serial.log
test "$(grep -acF "Loaded /" serial.log)" = "$(wc -l <modules.inc)"
grep -aF "Booted $release on aarch64" serial.log
grep -aF 'PASS ARM64 kernel and selected signed driver modules' serial.log || { tail -45 serial.log;exit 1; }
if grep -aqE 'FAIL ARM64 MSM|Kernel panic' serial.log; then
    tail -55 serial.log
    exit 1
fi
sha256sum "$image_dir/Image" lib/modules/"$release"/kernel/drivers/gpu/drm/msm/msm.ko
