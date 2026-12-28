#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -Eeuo pipefail
source_file=${1:?Pass the prepared qcom_battmgr.c}
core=${2:-$(dirname -- "$source_file")/power_supply_core.c}
dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
awk '
    /^struct power_supply_refresh \{/ || /^static bool power_supply_same_status\(/ {
        selected=1; sections++
    }
    selected { print }
    selected && /^}/ { selected=0 }
    END { if (sections != 2 || selected) exit 1 }
' "$core" > "$work/comparison.inc"
awk '
    /^static void uke_observation_changed\(/ { selected=1; functions++ }
    /^#define (NOTIF_|BATTMGR_UKE_STATUS_PUBLISH_MS)/ { print; next }
    /^static void qcom_battmgr_uke_report_battery_status\(/ { selected=1; functions++ }
    /^static (bool|void|int) qcom_battmgr_(uke_replacement_session|uke_battery_status_active|uke_battery_status_worker|uke_notify_battery_status|notification|pdr_notify|uke_stop|suspend|resume)\(/ { selected=1; functions++ }
    selected { print }
    selected && /^}/ { selected=0 }
    END { if (functions != 11 || selected) exit 1 }
' "$source_file" > "$work/implementation.inc"
"${CC:-gcc}" -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
    -fsanitize=undefined -fno-sanitize-recover=all -I"$work" \
    "$dir/battery-status-publication.c" -o "$work/check"
"$work/check"
