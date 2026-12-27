#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
if [[ -r ${UKE_WORKSPACE:-$PWD}/ortak/derleme-siniri ]]; then
    source "${UKE_WORKSPACE:-$PWD}/ortak/derleme-siniri"
fi
umask 077
image_dir=$(realpath -e "$1")
source_dir=$(dirname "$(realpath -e "$0")")
kernel=$(realpath -e "${2:?Linux source}")
policy_obj=
if [[ -n ${3:-} ]]; then policy_obj=$(realpath -e "$3"); fi
workspace=${UKE_WORKSPACE:-$PWD}
here=$(dirname "$(realpath "$workspace/senemos-derle.sh")")
source "$here/pc-env"
source "$here/pc-production.env"
release=$(<"$image_dir/kernel.release")
test -s "$image_dir/Image"
test -s "$image_dir/modules.tar.zst"
for option in CPU_FREQ_TIMES UID_SYS_STATS RT_SOFTIRQ_AWARE_SCHED NET_APF \
    LRU_GEN LRU_GEN_ENABLED SCHED_PROXY_EXEC PM_USERSPACE_AUTOSLEEP \
    ZRAM_ANDROID_IOCTL ZRAM_WRITEBACK DMABUF_HEAPS_SYSTEM_MOBILE ANDROID_WRAPFD \
    GCMA PAGE_PINNER FUSE_BPF ANDROID_USB_CONFIGFS_F_ACC ANDROID_USB_CONFIGFS_UEVENT \
    QCOM_UKE_MOBILE F2FS_FS SCHED_PELT_MULTIPLIER PM_QOS_CPU_SYSTEM_WAKEUP PTSHARE HUGETLB_PAGE HUGETLB_PMD_PAGE_TABLE_SHARING MODULE_SIG_FORCE; do
    grep -Fxq "CONFIG_$option=y" "$image_dir/config" ||
        { echo "Missing built-in option $option" >&2; exit 1; }
done
for option in DM_USER DM_BOW NETFILTER_XT_TARGET_IDLETIMER NETFILTER_XT_MATCH_QUOTA2 \
    DMABUF_HEAPS_CMA DMABUF_HEAPS_SYSTEM USB_F_ACCESSORY FUSE_FS ZRAM; do
    grep -Fxq "CONFIG_$option=m" "$image_dir/config" ||
        { echo "Expected module $option" >&2; exit 1; }
done
(cd "$image_dir" && sha256sum --check --quiet SHA256SUMS)
awk '/^MemAvailable:/{exit ($2 < 4*1024*1024)}' /proc/meminfo
df -Pk /tmp | awk 'NR==2{exit ($4<2*1024*1024)}'
work=$(mktemp -d /tmp/uke-mobile-arm64.XXXXXXXX)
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
for name in ath11k cma_heap system_heap zram dm_bow dm_user xt_IDLETIMER xt_quota2 usb_f_accessory fuse; do
    need_module "$name"
done
mkdir -p root/{dev,proc,sys} linux
cp "$kernel"/include/uapi/linux/{wrapfd,zram_ioctl,dma-heap,net_apf,fuse,bpf,dm-user}.h linux/
mkdir -p linux/netfilter
cp "$kernel"/include/uapi/linux/netfilter/xt_IDLETIMER.h linux/netfilter/
policy=()
if [[ -n $policy_obj ]]; then
    export SENEMOS_ARM64_ROOT
    bash "$source_dir/../power/mobile-policy.sh" "$kernel" "$work/mobile-policy.o"
    policy=(-DTEST_MOBILE_POLICY "$work/mobile-policy.o" "$policy_obj")
fi
dtb="$SENEMOS_VM_FEDORA_DTB"
if [[ ${UKE_VM_POLICY:-0} == 1 ]]; then
    need_module snd_aloop
    fdt="$kernel/scripts/dtc/libfdt"
    gcc -std=gnu11 -O2 -Wall -Werror -I"$fdt" "$source_dir/policy-virt.c" \
        "$fdt"/{fdt,fdt_check,fdt_ro,fdt_rw,fdt_wip,fdt_strerror,fdt_sw}.c -o policy-virt
    ./policy-virt <"$dtb" >virtual-policy.dtb
    dtb=$work/virtual-policy.dtb
    policy+=(-DTEST_VIRT_MOBILE)
fi
clang --target=aarch64-redhat-linux --sysroot="$SENEMOS_ARM64_ROOT" -fuse-ld=lld \
    -static -Wall -Wextra -Werror -O2 -I. "$source_dir/mobile.c" "${policy[@]}" -o root/sbin/init
truncate -s 160M backing.raw
mkfs.f2fs -f -q backing.raw
truncate -s 224M system.raw
sfdisk -q --sector-size 4096 system.raw <<'GPT'
label: gpt
unit: sectors

start=256, size=49152, name="linux"
GPT
mke2fs -q -F -t ext4 -L UKE_LINUX -b 4096 -E offset=1048576 -d root system.raw 49152
qemu=$SENEMOS_VM_ROOT
env TMPDIR="$work" LD_LIBRARY_PATH="$qemu/usr/lib64" timeout -k 3s 75s \
    "$qemu/usr/bin/qemu-system-aarch64" -L "$qemu/usr/share/qemu" \
    -machine virt,dtb-randomness=off -cpu max -smp 2 -m 1024 -nographic \
    -monitor none -nic none -no-reboot -kernel "$image_dir/Image" \
    -dtb "$dtb" -append 'bootconfig console=ttyAMA0' \
    -drive if=none,id=qa,format=raw,file=system.raw \
    -device virtio-blk-device,drive=qa,logical_block_size=4096,physical_block_size=4096,serial=UKE-STORAGE-ROOT \
    -drive if=none,id=backing,format=raw,file=backing.raw \
    -device virtio-blk-device,drive=backing,serial=ACK-TEST-SWAP \
    </dev/null > serial.log 2>&1 ||
    { tail -55 serial.log; exit 1; }
cat serial.log
grep -aF "Booted $release on aarch64" serial.log
grep -aF 'PASS mobile' serial.log
! grep -aqE 'FAIL|Kernel panic|BUG:|Oops:|WARNING: CPU:|KASAN:' serial.log || exit 1
