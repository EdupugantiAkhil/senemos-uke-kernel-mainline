#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
root=$(realpath -e "$1")
here=$(dirname "$(realpath -e "$0")")
dpu=$root/drivers/gpu/drm/msm/disp/dpu1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -n '/^struct o82_wire_format {/,/^};/p; /^static int o82_wire_state(/,/^}/p' "$dpu/dpu_o82_color.c" >"$work/actual-wire.inc"
sed -n '/^static int o82_color_preflight_error(/,/^}/p; /^int dpu_o82_color_init(/,/^}/p' "$dpu/dpu_o82_color.c" >"$work/actual-init.inc"
mkdir "$work/drm"
cp "$root/include/drm/uke-o82-edid.h" "$work/drm/"
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -I"$dpu" -I"$work" "$here/o82-hdr10-trial.c" -o "$work/check"
"$work/check"
