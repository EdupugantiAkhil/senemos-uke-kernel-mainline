#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the prepared C paths against synthetic, offline inputs.
set -euo pipefail
tree=$(realpath -e "${1:?linux}")
here=$(dirname "$(realpath -e "$0")")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
s=$tree/drivers/iio/common/uke-ssc
mkdir linux
cat >linux/types.h <<'END'
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef int64_t s64;
typedef int32_t s32;
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
END
sed -n '/^enum ssc_kind /,/^};/p' "$s/uke-ssc-iio.c" >kind.h
sed -n '/^static unsigned int ssc_sample_channels(/,/^}/p;/^static int ssc_sample_values(/,/^}/p' "$s/uke-ssc-iio.c" >als.h
"${CC:-gcc}" -I. -I"$s" -std=gnu11 -Wall -Werror -O2 -UNDEBUG \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/ssc-front-rgb.c" "$s/uke-ssc-protocol.c" -o test
./test
