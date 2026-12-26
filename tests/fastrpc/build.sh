#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Host cross-build. Arguments: Linux source, Fedora FastRPC usr tree, ARM64 sysroot, output.
set -euo pipefail
umask 077
[[ $# == 4 ]]
kernel=$(realpath -e "$1")
rpc=$(realpath -e "$2")
sysroot=$(realpath -e "$3")
mkdir -p "$4"
out=$(realpath -e "$4")
cd "$(dirname "$(realpath -e "$0")")"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp/misc"
cp "$kernel/include/uapi/misc/fastrpc.h" "$tmp/misc/"
"${HOSTCC:-gcc}" -O2 -Wall -Werror -UNDEBUG -fsanitize=undefined -fno-sanitize-recover=all \
    check-skeleton.c -o "$tmp/check"
"$tmp/check"
"${HOSTCXX:-g++}" -std=c++17 -O2 -Wall -Werror -UNDEBUG -fsanitize=undefined \
    -fno-sanitize-recover=all check-info.cpp -o "$tmp/info"
"$tmp/info"
clang --target=hexagon -mcpu=hexagonv73 -fPIC -ffreestanding -fno-stack-protector \
    -O2 -Wall -Werror -c uke-synx-skel.c -o "$tmp/skel.o"
ld.lld -shared -z max-page-size=4096 -z separate-loadable-segments --no-rosegment \
    --hash-style=sysv --no-undefined -soname libuke_synx_skel.so \
    -o "$out/libuke_synx_skel.so" "$tmp/skel.o"
clang++ --target=aarch64-linux-gnu --sysroot="$sysroot" --gcc-toolchain="$sysroot/usr" \
    -fuse-ld=lld -std=c++17 -fno-exceptions -fno-rtti -O2 -Wall -Werror \
    -I"$rpc/include/fastrpc" -I"$tmp" synx-transfer.cpp -L"$rpc/lib64" -lcdsprpc \
    -Wl,-z,now,-z,relro,--as-needed -o "$out/synx-transfer"
cd "$out"
LC_ALL=C readelf -h libuke_synx_skel.so | grep -Eq 'Flags: +0x73$'
LC_ALL=C readelf -h synx-transfer | grep -Eq 'Machine: +AArch64'
sha256sum libuke_synx_skel.so synx-transfer > SHA256SUMS
sha256sum -c SHA256SUMS
