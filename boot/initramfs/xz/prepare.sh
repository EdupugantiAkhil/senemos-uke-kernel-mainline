#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
umask 077
[[ $# == 2 || $# == 3 ]] || { echo 'Usage: prepare.sh BASE.cpio.gz NEW.cpio.xz [MODULES.cpio.gz]' >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
[[ -s $1 && ! -e $2 && ! -L $2 ]]
work=$(mktemp -d -- "$(dirname "$2")/.uke-xz.XXXXXXXX")
trap 'find "$work" -xdev -depth -delete' EXIT
unset XZ_DEFAULTS XZ_OPT
rustc --edition 2024 -D warnings -O "$here/filter.rs" -o "$work/filter"
rustc --edition 2024 -D warnings -O "$here/../../../tools/build/pc-payload-audit.rs" -o "$work/audit"
inputs=()
for src in "$1" "${@:3}"; do
    input="$work/input.${#inputs[@]}"
    gzip -dc -- "$src" > "$input"
    "$work/audit" < "$input"
    inputs+=("$input")
done
"$work/filter" "${inputs[@]}" > "$work/newc"
"$work/audit" < "$work/newc"
xz -T1 --check=crc32 --arm64 --lzma2=dict=8MiB -c "$work/newc" > "$work/archive"
xz -dc --memlimit-decompress=16MiB "$work/archive" | cmp "$work/newc" -
ln -T -- "$work/archive" "$2"
