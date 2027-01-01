#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# PC-only. Run the prepared panel worker and commit path with a fake clock,
# sensor and atomic state. Does not communicate with a display or sensor.
set -euo pipefail
export LC_ALL=C
umask 077
kernel=$(realpath -e "${1:?prepared Linux tree}")
panel=$kernel/drivers/gpu/drm/panel/panel-xiaomi-o82
here=$(cd -- "$(dirname -- "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
sed -n '/unsigned int ambient_generation, ambient_reference;/,/bool ambient_on, ambient_correcting/p' \
    "$panel.c" > "$work/state.h"
sed -n '
    /^#define O82_/p
    /^static unsigned int o82_balance_percent(/,/^static int o82_balance_set(/ {
        /^static int o82_balance_set(/!p
    }
    /^static s32 o82_ambient_target(/,/^static void o82_ambient_init(/ {
        /^static void o82_ambient_init(/!p
    }
' "$panel-ambient.h" > "$work/worker.h"
sed -n '/^static inline u16 dpu_crtc_o82_attenuate(/,/^}/p' \
    "$kernel/drivers/gpu/drm/msm/disp/dpu1/dpu_crtc.h" >> "$work/worker.h"
flags=(-std=gnu11 -Wall -Wextra -Werror -O2 -I"$work")
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=('-fsanitize=address,undefined' -fno-sanitize-recover=all -fno-omit-frame-pointer)
fi
"${CC:-cc}" "${flags[@]}" "$here/o82-ambient.c" -o "$work/ambient"
"$work/ambient"
