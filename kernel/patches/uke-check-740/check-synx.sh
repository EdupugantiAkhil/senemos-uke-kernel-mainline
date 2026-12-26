#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
ulimit -c 0
here=$(dirname "$(realpath -e "$0")")
src=$(realpath -e "$1")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
awk '
    /^#define (FASTRPC_MAX_STATIC_HANDLE|REMOTE_SCALARS_|FASTRPC_CTXID_|FASTRPC_DSP_PD_NOTIFY_CTX)/ {macro=1}
    macro {print; if(!/\\$/)macro=0; next}
    /^struct fastrpc_(synx|invoke_rsp) \{/ {inside=1}
    /^static (int|void) fastrpc_(context_put_wq|synx_control|rpmsg_callback)\(/ {inside=1}
    /^static .*fastrpc_synx_(signal|queue|ready|expire|finish|abort|validate|dispatch|state|cancel)\(/ {inside=1}
    inside {print}
    inside && /^};?$/ {inside=0; n++}
    END {exit (inside || n != 15)}
' "$src/drivers/misc/fastrpc.c" > "$tmp/synx.inc"
"${CC:-gcc}" -O2 -Wall -Werror -std=gnu11 -UNDEBUG -fsanitize=undefined \
    -fno-sanitize-recover=all -I"$tmp" -I"$src/include/uapi/misc" \
    "$here/pc-synx.c" -o "$tmp/test"
"$tmp/test"
