#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Read back a private PC build and validate both early module sets.
set -euo pipefail
umask 077
[[ $# == 3 ]] || { echo 'Usage: check-linked.sh LINUX_TREE COMMON DEVELOPMENT_OUTPUT' >&2; exit 2; }
repo=$(cd "$(dirname "$0")/../../.." && pwd)
tree=$(realpath -e "$1")
common=$(realpath -e "$2")
src=$(realpath -e "$3")
release=$(<"$src/kernel.release")
[[ $release =~ ^7\.4\.0-[1-9][0-9]*-senemos-development$ ]]
(cd "$src"; sha256sum --strict -c SHA256SUMS)
inputs=$common/indirilen/7.4.x
work=$(mktemp -d)
trap 'find "$work" -xdev -depth -delete' EXIT
cd "$work"
unset XZ_DEFAULTS XZ_OPT
g++ -std=c++20 -O2 "$inputs/boot-image.cpp" -o packer
rustc --edition 2024 -D warnings -O "$repo/tools/build/inspect-embedded-initramfs.rs" -o inspect
./packer create-bootloader-compat "$src/Image" boot.img
./packer extract boot.img Image
cmp Image "$src/Image"
[[ $(stat -c%s Image) -le 96464896 ]]
archive=$src/boot-initramfs.cpio.xz
for tool in "$repo/tools/build/inspect-embedded-initramfs.sh" ./inspect; do
    dir=${tool##*/}
    "$tool" boot.img "$src/System.map" "$dir.map"
    cmp "$archive" "$dir.map/initramfs.cpio.xz"
    jq '{boot:.}' "$dir.map/receipt.json" >manifest
    "$tool" boot.img --receipt manifest "$dir.digest"
    cmp "$archive" "$dir.digest/initramfs.cpio.xz"
    jq '.boot.initramfs_sha256=("0"*64)' manifest >bad
    if "$tool" boot.img --receipt bad "$dir.bad" 2>err; then exit 1; fi
    grep -Eq 'No embedded (archive matches|initramfs)' err
done
mkdir outer inner
(cd outer; xz -dc --memlimit-decompress=16MiB "$archive" |
    cpio --quiet -idm --no-absolute-filenames --no-preserve-owner -f 'dev/*')
printf 'uke-shared-boot-v1\n%s\n' "$release" | cmp - outer/etc/uke-shared-boot.profile
for name in crypto ssl; do
    [[ -s outer/usr/lib64/lib$name.so.4 ]]
    if compgen -G "outer/usr/lib64/lib$name.so.3*" >/dev/null; then exit 1; fi
done
android=outer/usr/lib/uke-shared-android
payload=$android/first-stage.cpio.gz
gzip -dc "$payload" >first.cpio
{
    echo 'uke-android-first-stage 1'
    echo "$release"
    printf '%s %s %s\n' "$(stat -c%s "$payload")" "$(stat -c%s first.cpio)" "$(sha256sum <"$payload" | cut -d' ' -f1)"
    echo '4096 c6087a6faf9485577cca422b86317117bb7c51783149c0dbe936e5fab20287a0'
} | cmp - "$android/manifest"
(cd inner; cpio --quiet -idm --no-absolute-filenames --no-preserve-owner 'lib/modules/*' <../first.cpio)
check_modules() {
    local directory=$1 count=$2
    test "$(find "$directory" -name '*.ko*' -type f | wc -l)" == "$count"
    bash "$inputs/kernel-module-signatures-contract.sh" "$tree" "$directory/$release" "$src/signing_key.x509"
}
check_modules outer/usr/lib/modules 107
check_modules inner/lib/modules 34
echo 'PASS linked XZ, both readers, release metadata and module signatures'
