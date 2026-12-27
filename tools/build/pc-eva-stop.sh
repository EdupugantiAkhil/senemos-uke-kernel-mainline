#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Replay actual Uke stop code with process-private clocks, resets and DMA.
set -euo pipefail
ulimit -c 0
media=$(realpath -e "$1/drivers/media/platform/qcom")
here=$(dirname "$(realpath -e "$0")")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
sed -n '/^enum uke_eva_shutdown {/,/^};/p; /^struct uke_eva_power {/,/^};/p' "$media/uke-eva-power.h" >power.inc
sed -n '/^enum uke_eva_pas_phase {/,/^};/p; /^struct uke_eva_pas {/,/^};/p' "$media/uke-eva-pas.h" >pas.inc
sed -n '/^#define EVA_/p' "$media/uke-eva-power.c" >regs.inc
sed -n '/^#define EVA_\(CC_\|SS_IDLE\|SS_DMA\|WRAPPER_CORE\|NOC_RESET\|CORE_LPI\|CORE_BRIDGE\)/p' "$media/uke-eva-vpu5.c" >>regs.inc
{
    sed -n '/^int uke_eva_pas_stop(/,/^}/p; /^int uke_eva_pas_retire(/,/^}/p' "$media/uke-eva-pas.c"
    sed -n '/^static int eva_vpu5_dma_idle(/,/^}/p; /^int uke_eva_vpu5_retire(/,/^}/p
            /^static int eva_vpu5_handoff_core(/,/^}/p; /^static int eva_vpu5_drain_core(/,/^}/p
            /^static int eva_vpu5_wait_core_idle(/,/^}/p
            /^int uke_eva_vpu5_check_dma_idle(/,/^}/p' "$media/uke-eva-vpu5.c"
    sed -n '/^static int eva_deassert(/,/^int uke_eva_power_on(/{ /^int uke_eva_power_on(/!p; }' "$media/uke-eva-power.c"
    sed -n '/^static int sm7675_eva_stop(/,/^}/p' "$media/sm7675-eva-platform.c"
} >stop.inc
for cc in gcc clang; do
    "$cc" -std=gnu11 -O2 -Wall -Werror -UNDEBUG -I. -fsanitize=address,undefined \
        -fno-sanitize-recover=all -c "$here/pc-eva-stop.c" -o test.o
    gcc -fsanitize=address,undefined test.o -o test
    ./test
done
