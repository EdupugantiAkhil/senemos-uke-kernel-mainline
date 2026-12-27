#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the kernel's session close paths with a simulated CVP peer on the PC.
set -euo pipefail
ulimit -c 0
media=$(realpath -e "$1/drivers/media/platform/qcom")
here=$(dirname "$(realpath -e "$0")")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
sed -n '/^enum uke_eva_vpu5_reply_kind {/,/^};/p
        /^enum uke_eva_dme_state {/,/^};/p
        /^struct uke_eva_vpu5_expected_reply {/,/^};/p' "$media/uke-eva-vpu5.h" >types.inc
sed -n '/^#define EVA_/p' "$media/uke-eva-vpu5.c" >>types.inc
sed -n '/^static int eva_vpu5_reply_result(/,/^}/p
        /^static int eva_vpu5_receive(/,/^}/p
        /^static void eva_vpu5_drain_reply(/,/^}/p' "$media/uke-eva-vpu5.c" >receive.inc
sed -n '/^static int eva_vpu5_exchange(/,/^int uke_eva_vpu5_test_session(/{ /^int uke_eva_vpu5_test_session(/!p; }
        /^int uke_eva_vpu5_stop_dme(/,/^}/p' "$media/uke-eva-vpu5.c" >drain.inc
for cc in gcc clang; do
    "$cc" -std=gnu11 -O2 -Wall -Werror -I. -I"$media" -UNDEBUG -fsanitize=address,undefined \
        -fno-sanitize-recover=all -c "$here/pc-eva-drain.c" -o test.o
    gcc -fsanitize=address,undefined test.o -o test
    ./test
done
