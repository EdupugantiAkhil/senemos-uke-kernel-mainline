#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the actual MEMLAT worker with deterministic pinned-event and SMP fixtures.
set -Eeuo pipefail
src=${1:?Pass the prepared drivers/soc/qcom/uke-memlat.c}
dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
tmp=$(mktemp -d)
trap 'rm -r -- "$tmp"' EXIT
awk '
    /^#define UKE_MEMLAT_(MONITORS|SAMPLE_MS) / {print}
    /^struct uke_memlat(_cpu|_monitor)? \{/ {take=1; n++}
    take {print}
    take && /^}/ {take=0}
    END {if(take || n!=3) exit 1}
' "$src" >"$tmp/state.h"
awk '
    /^static (bool|void|u32) uke_(memlat_(active|read_cpu|sample)|map_vote)\(/ {take=1; n++}
    take {print}
    take && /^}/ {take=0}
    END {if(take || n!=4) exit 1}
' "$src" >"$tmp/worker.h" || { echo 'Missing conditional MEMLAT sampler' >&2; exit 1; }
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Wextra -Werror -UNDEBUG \
    -fsanitize=undefined -fno-sanitize-recover=all \
    -I"$tmp" -I"$(dirname -- "$src")" "$dir/memlat-sample.c" -o "$tmp/test"
"$tmp/test"
