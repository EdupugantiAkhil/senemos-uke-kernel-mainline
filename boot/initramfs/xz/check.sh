#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise both copies in isolated roots with no device nodes or host mounts.
set -euo pipefail
export LC_ALL=C
umask 077
unset XZ_OPT XZ_DEFAULTS
[[ $# == 2 ]]
here=$(dirname "$(realpath -e -- "$0")")
src=$(realpath -e -- "$1")
candidate=$(realpath -e -- "$2")
work=$(mktemp -d)
trap 'find "$work" -xdev -depth -delete' EXIT
cd "$work"
printf '%s  %s\n' "${SENEMOS_QEMU_SHA256:?}" "${SENEMOS_QEMU:?}" | sha256sum --strict -c -
clang --target=aarch64-redhat-linux --sysroot="${SENEMOS_ARM64_ROOT:?}" -fuse-ld=lld \
    -Wall -Wextra -Werror -O2 "$here/smoke.c" -o load-check -ldl

exercise() {
    local d=$1 i dir
    q(){ unshare -Ur chroot "$d" /qemu -E LD_BIND_NOW=1 "$@"; }
    mkdir -p "$d"/{proc/self,sys/firmware/devicetree/base/chosen,run}
    printf 'xiaomi,uke\0qcom,sm7675\0' > "$d/sys/firmware/devicetree/base/compatible"
    for i in normal charger conflict override mounted continue; do
        printf '1 0 0:1 / / rw - rootfs rootfs rw\n' > "$d/proc/self/mountinfo"
        printf 'androidboot.mode=charger\n' > "$d/proc/cmdline"
        : >"$d/sys/firmware/devicetree/base/chosen/bootargs"
        case "$i" in
        normal) echo 'androidboot.mode=normal' >"$d/proc/cmdline";;
        conflict) echo 'androidboot.mode=normal' > "$d/sys/firmware/devicetree/base/chosen/bootargs";;
        override) echo 'androidboot.mode=charger rd.break' >"$d/proc/cmdline";;
        mounted) echo '2 1 8:0 / /sysroot ro - ext4 /dev/root ro' >> "$d/proc/self/mountinfo";;
        continue) printf 'format=1\naction=normal-boot\n' > "$d/run/uke-early-charge-continue"; chmod 600 "$d/run/uke-early-charge-continue";;
        esac
        dir=$(mktemp -d "$d/run/test.XXXXXX")
        echo "$i"
        q /usr/libexec/uke-offline-charge --status
        q /usr/lib/systemd/system-generators/uke-offline-target-generator /run "/run/${dir##*/}" /run
        find "$dir" -type l -printf '%f %l\n'|sort
        if [[ "$i" = charger ]];then
            test "$(readlink "$dir/initrd.target")" = /usr/lib/systemd/system/uke-early-charge.target
            test "$(readlink "$dir/sysroot.mount")" = /dev/null
        else test -z "$(ls -A "$dir")"; fi
    done
    rm "$d/run/uke-early-charge-continue"
    q /load-check libcryptsetup.so.12 libcrypto.so.4 libssl.so.4 \
        libfdisk.so.1 libX11.so.6 libpangocairo-1.0.so.0 /usr/lib64/plymouth/uke-physical.so
    q /usr/bin/plymouth --help > /dev/null
    q /usr/bin/plymouthd --help > /dev/null
    q /usr/bin/lpdump --help >lpdump.log 2>&1 || test "$?" -eq 1
    grep -iq lpdump lpdump.log
    q /usr/bin/systemctl --version
    q /usr/bin/kmod --version
    q /usr/bin/sha256sum /usr/libexec/uke-hwkm-luks
    q /usr/bin/sha256sum /usr/libexec/senemos-uke/uke-emergency-adsp
}
for variant in source candidate; do
    decoder=(gzip -dc "$src")
    if [[ $variant == candidate ]]; then decoder=(xz -dc "$candidate"); fi
    mkdir "$variant"
    (cd "$variant"; "${decoder[@]}" |
        cpio --quiet -idm --no-absolute-filenames --no-preserve-owner -f 'dev/*')
    install -m755 "$SENEMOS_QEMU" "$variant/qemu"
    install -m755 load-check "$variant/load-check"
    (cd "$variant"; find . -type f ! -path './usr/lib64/libcrypto.so.3.5.9' \
        ! -path './usr/lib64/libssl.so.3.5.9' -print0 | sort -z | xargs -0 sha256sum) >"$variant.sha256"
    exercise "$variant" >"$variant.log"
done
diff -u source.sha256 candidate.sha256
diff -u source.log candidate.log
for lib in crypto ssl; do
    test -L "source/usr/lib64/lib$lib.so.3"
    ! compgen -G "candidate/usr/lib64/lib$lib.so.3*" >/dev/null || exit 1
done
echo 'PASS OpenSSL 4, Plymouth, super metadata, systemd, offline charger and retained files'
