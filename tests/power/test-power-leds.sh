#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the power supply change worker and LED update functions on the host.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=${1:?Pass the prepared Linux tree}/drivers/power/supply
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

sed -n '/^struct power_supply_refresh {/,/^};/p
        /^static bool power_supply_same_status(/,/^}/p
        /^static int power_supply_class_uevent(/,/^}/p' \
    "$src/power_supply_core.c" >"$tmp/refresh.h"
sed -n '/^struct power_supply_led_trigger {/,/^}/p
        /^#define trigger_to_psy_trigger/,+1p
        /^static int power_supply_led_trigger_activate(/,/^}/p
        /^static void power_supply_update_status_leds(/,/^}/p
        /^static void power_supply_update_online_leds(/,/^}/p
        /^static bool power_supply_trigger_bound(/,/^}/p
        /^void power_supply_update_leds(/,/^}/p' \
    "$src/power_supply_leds.c" >"$tmp/led.h"
sed -n '/^static void power_supply_changed_work(/,/^}/p
        /^static void power_supply_queue_change(/,/^}/p
        /^void power_supply_changed(/,/^}/p
        /^void power_supply_refresh_status(/,/^}/p' \
    "$src/power_supply_core.c" >"$tmp/worker.h"
awk '
    /^(extern )?void power_supply_update_leds\(/ { selected=1 }
    selected { print }
    selected && /;/ { done=1; exit }
    END { if (!done) exit 1 }
' \
    "$src/power_supply.h" >"$tmp/prototype.h"
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -UNDEBUG -O2 -pthread \
    -I"$tmp" "$here/power-leds.c" -o "$tmp/test"
"$tmp/test"
