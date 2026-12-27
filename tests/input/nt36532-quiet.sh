#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Compare the production Rust path with a build forced through the C fallback.
set -euo pipefail
ulimit -c 0
src=$(realpath -e "${1:?Pass the Linux source directory}/drivers/input/touchscreen/nt36532-uke")
dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/linux"
cd "$work"
cat >linux/types.h <<'TYPES'
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef int16_t s16;
typedef int32_t s32;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
TYPES
printf '#define min(x, y) ((x) < (y) ? (x) : (y))\n' >linux/minmax.h
cat >linux/unaligned.h <<'TYPES'
#include <linux/types.h>
static inline u16 get_unaligned_le16(const u8 *v)
{
	return (u16)(v[0] | (u16)v[1] << 8);
}
TYPES
cp "$src"/{uke_edge,uke_quiet}.rs .
cat >matrix.rs <<'RUST'
#![no_std]
mod uke_edge;
mod uke_quiet;
#[panic_handler]
fn panic(_: &core::panic::PanicInfo<'_>) -> ! {
    extern "C" { fn abort() -> !; }
    // SAFETY: the test executable links the C runtime.
    unsafe { abort() }
}
RUST
"${RUSTC:-rustc}" --cfg CONFIG_RUST --edition=2021 -O -C panic=abort -C overflow-checks=y \
    --crate-type staticlib matrix.rs -o libmatrix.a
cc=("${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Wconversion -Werror -UNDEBUG -DCONFIG_RUST \
    -fsanitize=undefined -fno-sanitize-recover=all -I. -I"$src")
source_file=$src/nt36532-uke-matrix.c
"${cc[@]}" -c "$source_file" -o current.o
"${cc[@]}" -Dnvt_uke_matrix_process=reference_process -Dnvt_uke_matrix_reset=reference_reset \
    -Dnvt_uke_matrix_set_wet_filter=reference_wet -Dnvt_uke_quiet_adapt=decline \
    -c "$source_file" -o reference.o
"${cc[@]}" "$dir/nt36532-quiet.c" current.o reference.o libmatrix.a -Wl,--gc-sections -o compare
if [[ -n ${RUNNER:-} ]]; then "$RUNNER" ./compare; else ./compare; fi
