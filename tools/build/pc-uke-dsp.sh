#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Build host checks from the selected Linux tree without loading any DSP code.
set -euo pipefail
ulimit -c 0
tree=$(realpath -e "$1")
base=$(dirname "$(realpath -e "$0")")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
q="$tree/sound/soc/qcom/qdsp6"
ssc="$tree/drivers/iio/common/uke-ssc"
rpc="$tree/drivers/misc/fastrpc.c"
sed -n '/^#define FS19XX_REG_STATUS/,/^#define FS19XX_TSCTRL_TSEN/p; /^static int fs19xx_check_health(/,/^}/p; /^static int fs19xx_unmute_output(/,/^}/p' "$tree/sound/soc/codecs/fs19xx.c" > "$tmp/amp.inc"
sed '/^#include/d' "$ssc/uke-ssc-protocol.h" "$ssc/uke-ssc-protocol.c" > "$tmp/ssc.inc"
sed '/^#include/d' "$q/uke-voice.h" > "$tmp/voice.inc"
sed -n '/^static int fastrpc_wait_input(/,/^}/p' "$rpc" > "$tmp/fence.inc"
sed -n '/^static void apm_populate_module_list_obj(/,/^}/p' "$q/audioreach.c" > "$tmp/decoder.inc"
sed -n '/^void uke_fw_fastrpc_begin(/,/^}/p; /^static unsigned int uke_rpc_bucket(/,/^}/p; /^void uke_fw_fastrpc_invoke(/,/^}/p' \
    "$tree/arch/arm64/kernel/uke-firmware.c" > "$tmp/load.inc"
sed -n '/^#define MODULE_ID_/p; /^#define AR_MAX_MOD_LINKS/p' "$q/audioreach.h" > "$tmp/modules.inc"
rustc --edition=2021 --crate-type staticlib -C opt-level=2 -C panic=abort \
    "$q/uke_voice.rs" -o "$tmp/voice.a"
for cc in gcc clang; do
    "$cc" -O2 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
        -I"$tmp" -I"$tree/include/uapi/misc" -c "$base/pc-uke-dsp.c" -o "$tmp/check.o"
    gcc -fsanitize=undefined "$tmp/check.o" "$tmp/voice.a" -lpthread -lm -ldl -o "$tmp/check"
    "$tmp/check"
done
