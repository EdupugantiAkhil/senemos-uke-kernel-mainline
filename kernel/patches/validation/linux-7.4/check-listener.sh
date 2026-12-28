#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Build the real operation classifier and locked accounting with a test clock.
set -euo pipefail
ulimit -c 0
here=$(dirname "$(realpath -e "$0")")
src=$(realpath -e "$1")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
{
    sed -n '/^enum uke_rpc_op {/,/^};/p; /^struct uke_rpc_session {/,/^};/p' \
        "$src/include/linux/uke-firmware.h"
    sed -n '/^#define USER_PD[[:space:]]/p; /^#define FASTRPC_BUILD_SCALARS(/,/^$/p
        /^#define FASTRPC_SCALARS(/,/^$/p
        /^static enum uke_rpc_op fastrpc_uke_op(/,/^}/p' "$src/drivers/misc/fastrpc.c"
    sed -n '/^\/\* All counters describe non-secure CDSP/,/^} htp;/p
        /^#define UKE_DSP_BAD_STATE /,/^EXPORT_SYMBOL_GPL(uke_fw_fastrpc_invoke);/ {
            /^EXPORT_SYMBOL_GPL/!p
        }' "$src/arch/arm64/kernel/uke-firmware.c"
} > "$tmp/listener.inc"
"${CC:-gcc}" -O2 -Wall -Werror -std=gnu11 -UNDEBUG -fsanitize=undefined \
    -fno-sanitize-recover=all -I"$tmp" "$here/pc-listener.c" -o "$tmp/test"
"$tmp/test"
