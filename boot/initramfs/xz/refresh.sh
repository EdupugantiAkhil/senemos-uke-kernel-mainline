#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# The workspace template includes a release-specific shared boot selector
# and a signed Android module set. Rebind both to this image-only build.
set -euo pipefail
umask 077
[[ $# == 4 ]]
here=$(cd "$(dirname "$0")" && pwd)
base=$(realpath -e "$1")
raw=$(realpath -e "$2")
release=$3
[[ $release =~ ^7\.4\.0-[1-9][0-9]*-senemos-development$ ]]
mkdir "$4"
cd "$4"
printf '%s  %s\n' 68056d0798f47a9222171a2d2f839fb78385b019318f6d1453104f07a0419354 "$base" | sha256sum -c --strict -
rustc --edition 2024 -D warnings -O "$here/refresh.rs" -o refresh
android=usr/lib/uke-shared-android
mkdir -p "$android" etc
gzip -dc "$base" | cpio --quiet -i --to-stdout "$android/first-stage.cpio.gz" >android.gz
gzip -dc "$base" | cpio --quiet -i --to-stdout "$android/manifest" >manifest
old=lib/modules/7.4.0-9-unstable
new=lib/modules/$release
gzip -dc android.gz | cpio --quiet -it >names
gzip -dc android.gz | cpio --quiet -id --no-absolute-filenames "$old/modules.*"
while read -r path; do
    [[ $path == "$old/kernel/"*.ko ]] || continue
    module=${path#"$old/"}
    [[ $module =~ ^kernel/[a-zA-Z0-9_./-]+\.ko$ && $module != *..* ]]
    src=$raw/$new/$module
    [[ $(modinfo -F vermagic "$src") == "$release "* && -n $(modinfo -F signer "$src") ]]
    install -Dm644 "$src" "$new/$module"
done <names
for item in modules.order modules.builtin modules.builtin.modinfo; do
    cp "$raw/$new/$item" "$new/"
done
depmod -b "$PWD" "$release"
for item in modules.load modules.blocklist modules.options; do cp "$old/$item" "$new/"; done
deps(){ perl -ane 'my $m=shift @F; print join(" ",$m,sort @F),"\n"' "$1" | LC_ALL=C sort; }
diff -u <(deps "$old/modules.dep") <(deps "$new/modules.dep")
cp "$old/modules.dep" "$new/"
gzip -dc android.gz | ./refresh "$PWD" "$release" android >inner
payload=$android/first-stage.cpio.gz
gzip -n -9 -c inner >"$payload"
printf 'uke-shared-boot-v1\n%s\n' "$release" >etc/uke-shared-boot.profile
{
    head -1 manifest
    echo "$release"
    printf '%s %s %s\n' "$(stat -c%s "$payload")" "$(stat -c%s inner)" "$(sha256sum <"$payload" | cut -d' ' -f1)"
    sed -n '4p' manifest
} >"$android/manifest"
gzip -dc "$base" | ./refresh "$PWD" "$release" base | gzip -n -1 >refreshed.gz
