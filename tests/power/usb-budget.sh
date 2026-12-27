#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the actual provider, request worker and suspend gates without hardware.
set -euo pipefail
kernel=${1:?Pass the prepared kernel tree}
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
tmp=$(mktemp -d)
trap 'rm -r -- "$tmp"' EXIT
power="$kernel/drivers/power/supply/qcom_battmgr.c"
dwc="$kernel/drivers/usb/dwc3"
awk '
    /^struct qcom_battmgr_usb \{/ {take=1; count++}
    take {print}
    take && /^};/ {take=0}
    END {if (take || count != 1) exit 1}
' "$power" >"$tmp/supply.h"
awk '
    /^[ \t]*(struct delayed_work|unsigned int|u32|unsigned long|spinlock_t|bool)[ \t]+(vbus_draw_[a-z_]+|current_limit);$/ {print}
' "$dwc/core.h" >"$tmp/fields.h"
awk '
    /^static int qcom_battmgr_usb_set_property\(/ ||
    /^static void dwc3_vbus_draw_(work|pause|resume)\(/ {take=1; count++}
    take {print}
    take && /^}/ {take=0}
    END {if (take || count != 4) exit 1}
' "$power" "$dwc/core.c" >"$tmp/functions.h"
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Wextra -Werror -UNDEBUG \
    -fsanitize=undefined -fno-sanitize-recover=all \
    -I"$tmp" "$here/usb-budget.c" -o "$tmp/test"
"$tmp/test"
