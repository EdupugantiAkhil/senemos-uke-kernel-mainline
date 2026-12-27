#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# PC-only integration test, using the installed Fedora kernel in a guest.
# Pass an x86_64 ukectl-cli build. Use QEMU_X86 to select a QEMU wrapper.
# The guest has no disks, USB passthrough or external network. Its only
# network path is cdc_ncm -> dummy_hcd -> usb_f_ncm between two namespaces.
set -euo pipefail
umask 077
export LC_ALL=C
if [[ $# != 2 || ( $2 != traffic && $2 != unplug ) ]]; then
    echo "Usage: $0 PATH_TO_UKECTL_CLI traffic|unplug" >&2
    exit 64
fi
[[ $EUID != 0 && $(uname -m) == x86_64 && -w /dev/kvm ]]
cli=$(realpath -e "$1")
kernel=/boot/vmlinuz-$(uname -r)
[[ -x $cli && -r $kernel ]]
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir -p guest/{dev,sys,proc,tmp,run,bin,lib64,mods,etc,var,board/devicetree/base}
cd guest
ln -s /run var/run
ln -s bash bin/sh
printf 'xiaomi,uke\0qcom,sm7675\0' >board/devicetree/base/compatible
cp "$cli" bin/ukectl
strip bin/ukectl
for tool in cat sleep head sha256sum ip insmod mount ln mkdir readlink grep timeout socat bash; do
    cp -L "/usr/bin/$tool" "bin/$tool"
done
ldd bin/* >../libraries
if grep -F 'not found' ../libraries; then exit 1; fi
while read -r lib; do
    cp -L "$lib" lib64/
done < <(awk '{for(i=1;i<=NF;i++) if ($i~/^\//)print $i}' ../libraries | sort -u)
echo 'root:x:0:0:root:/:/bin/bash' >etc/passwd
echo 'root:x:0:' >etc/group
echo 'hosts: files' >etc/nsswitch.conf
echo '127.0.0.1 localhost' >etc/hosts
echo 'tcp 6 TCP' >etc/protocols
for name in dummy_hcd usb_f_ncm cdc_ncm; do
    modprobe --show-depends "$name" >>../dependencies
done
while read -r path; do
    dest=mods/$(basename "$path" | sed 's/\.ko\..*/.ko/')
    [[ $dest =~ ^mods/[a-zA-Z0-9_-]+\.ko$ ]]
    case "$path" in
        *.ko.xz) xzcat "$path" >"$dest" ;;
        *.ko.zst) zstdcat "$path" >"$dest" ;;
        *.ko) cp "$path" "$dest" ;;
        *) exit 1 ;;
    esac
    arg=""
    [[ $dest != mods/dummy_hcd.ko ]] || arg='is_super_speed=1'
    printf 'insmod /%s %s\n' "$dest" "$arg" >>load
done < <(awk '/^insmod / && !seen[$2]++ {print $2}' ../dependencies)

cat >init <<'GUEST'
#!/bin/bash
[[ $$ == 1 && -f /mods/dummy_hcd.ko ]] || exit 64
export PATH=/bin HOME=/tmp LC_ALL=C
set -euo pipefail
mount -t proc proc /proc
grep -qw uke_ncm_vm /proc/cmdline || exit 65
mount -t devtmpfs devtmpfs /dev
mount -t sysfs sysfs /sys
finish() {
    echo "init status $1"
    # Flush the serial console before the kernel prints shutdown messages.
    sleep 0.3
    echo o >/proc/sysrq-trigger
    sleep 1
    echo b >/proc/sysrq-trigger
}
trap 'finish $?' EXIT
trap 'echo FAILED at $LINENO' ERR
. /load
mount -t configfs configfs /sys/kernel/config
# The board identity is synthetic. All USB and network attributes are live.
mount --bind /board /sys/firmware
ukectl --version
g=/sys/kernel/config/usb_gadget/uke_session
mkdir "$g"
cd "$g"
echo 0x1d6b > idVendor
echo 0x0104 > idProduct
mkdir strings/0x409
echo 'Uke Linux' > strings/0x409/product
mkdir configs/c.1 configs/c.1/strings/0x409 functions/ncm.usb0
echo ethernet >configs/c.1/strings/0x409/configuration
ln -s "$g/functions/ncm.usb0" "$g/configs/c.1/ncm.usb0"
if ukectl usb ncm status; then exit 60; fi
echo dummy_udc.0 >UDC
sleep 1
tablet=$(cat functions/ncm.usb0/ifname)
host=
for n in /sys/class/net/*; do
    if [[ $(readlink -f "$n/device/driver") == */cdc_ncm ]];then host=${n##*/};fi
done
echo "gadget=$tablet peer=$host"
[[ -n "$host" && "$tablet" != "$host" ]]
echo 1 >/proc/sys/net/ipv6/conf/all/disable_ipv6
echo 1 >/proc/sys/net/ipv6/conf/default/disable_ipv6
ip netns add pc
ip link set "$host" netns pc
ip link set "$tablet" up
ip address add 169.254.42.1/24 dev "$tablet"
pc() { ip netns exec pc "$@"; }
pc ip link set "$host" up
pc ip address add 169.254.42.2/24 dev "$host"
sleep 0.5
ukectl usb ncm status
ukectl usb ncm trial > /tmp/metrics 2>&1 & pid=$!
sleep 0.5
bytes=$((16*1024*1024))
hash=$(head -c "$bytes" /dev/zero | sha256sum)
timeout 8 socat -u TCP4-LISTEN:4401,bind=169.254.42.1 - | sha256sum >/tmp/rx & reader=$!
sleep 0.2
head -c "$bytes" /dev/zero | pc timeout 8 socat -u - TCP4:169.254.42.1:4401
wait "$reader"
[[ $(cat /tmp/rx) == "$hash" ]]
echo "PASS peer to gadget hash"
pc timeout 8 socat -u TCP4-LISTEN:4402,bind=169.254.42.2 - | sha256sum >/tmp/tx & reader=$!
sleep 0.2
head -c "$bytes" /dev/zero | timeout 8 socat -u - TCP4:169.254.42.2:4402
wait "$reader"
[[ $(cat /tmp/tx) == "$hash" ]]
echo "PASS gadget to peer hash"
if grep -qw unplug /proc/cmdline;then
    echo "" >UDC
    sleep .3
    echo dummy_udc.0 >UDC
    if wait "$pid";then exit 30;fi
    cat /tmp/metrics
    grep -Eq 'Discarding|Waiting for the PC' /tmp/metrics
    echo "PASS reconnect rejected"
else
    result=0
    wait "$pid" || result=$?
    cat /tmp/metrics
    [[ $result == 0 ]]
    grep -q 'CPU busy' /tmp/metrics
    [[ $(grep -c '0 errors, 0 drops' /tmp/metrics) == 2 ]]
    for p in /sys/class/net/"$tablet"/statistics/{rx,tx}_bytes;do [[ $(<"$p") -ge $bytes ]];done
    echo "PASS bidirectional 16 MiB each way"
fi
GUEST
chmod 755 init
find . -print0 | cpio --null --quiet -o -H newc >../boot.cpio
cd ..
timeout -k 2 40 "${QEMU_X86:-qemu-system-x86_64}" \
    -enable-kvm -cpu host -smp 2 -m 768 -nodefaults -no-reboot \
    -display none -monitor none -nic none -serial stdio \
    -kernel "$kernel" -initrd boot.cpio \
    -append "console=ttyS0 panic=-1 quiet rdinit=/init uke_ncm_vm $2" | tee console
grep -q '^init status 0' console
grep -q '^PASS peer to gadget hash' console
grep -q '^PASS gadget to peer hash' console
case "$2" in
    traffic) grep -q '^PASS bidirectional 16 MiB each way' console ;;
    unplug) grep -q '^PASS reconnect rejected' console ;;
esac
