#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
assets=$(cd "$(dirname "$0")" && pwd -P)
p=sound/soc/qcom/qdsp6
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
sed -n '/^#define UKE_VI_CHANNELS/,/^struct uke_vi_session \*uke_vi_session_open/{/^struct uke_vi_session \*uke_vi_session_open/d; p;}' \
    "$p/uke-fs19xx-vi-session.h" > "$tmp/actual-layout-types.inc"
sed -n '/^static void uke_vi_accumulate_halfword/,/^int uke_vi_session_close/{/^int uke_vi_session_close/d; p;}' \
    "$p/uke-fs19xx-vi-session.c" > "$tmp/actual-layout-sample.inc"
"${CC:-gcc}" -Wall -Wextra -Werror -std=gnu11 -UNDEBUG -O2 -I"$p" -I"$tmp" "$assets/check.c" -o "$tmp/check"
"$tmp/check"

# The previous source contract has no Rust observer.
if ! grep -q UKE_VI_MOMENTS "$tmp/actual-layout-types.inc"; then
    [[ ! -e "$p/uke_vi_moments.rs" ]]
    exit 0
fi
{
    grep -F 'seq_printf(result, "frames %u' "$p/q6apm.c"
    sed -n '/seq_puts(result, "moments-v1/,/^[[:space:]]*return 0;/{ /return 0;/!p; }' "$p/q6apm.c"
} > "$tmp/actual-print.inc"
grep -q moments-v1 "$tmp/actual-print.inc"
cc=("${CC:-gcc}")
rust=(rustc --edition 2021 -Dwarnings -C panic=abort -C overflow-checks=yes -O --crate-type staticlib)
run=()
if [[ ${VI_ARM64:-0} == 1 ]]; then
    root=${SENEMOS_ARM64_ROOT:?}
    rust+=(--target aarch64-unknown-linux-gnu --sysroot "$root/usr")
    cc=(clang --target=aarch64-linux-gnu --sysroot="$root" --gcc-toolchain="$root/usr" -fuse-ld=lld)
    run=("${SENEMOS_QEMU:?}" -L "$root")
fi
"${rust[@]}" "$p/uke_vi_moments.rs" -o "$tmp/moments.a"
"${cc[@]}" -std=gnu11 -UNDEBUG -Wall -Wextra -Werror -O2 -DCONFIG_RUST \
    -fsanitize=undefined -fsanitize-undefined-trap-on-error -I"$p" -I"$tmp" \
    "$assets/check.c" "$tmp/moments.a" -lm -ldl -pthread -o "$tmp/check-moments"

# Check the PC reader against the actual kernel formatter and independent
# centered signals. Never open a live stream or issue a mixer command here.
rustc --edition 2021 -Dwarnings -O "$assets/review.rs" -o "$tmp/review"
"${run[@]}" "$tmp/check-moments" > "$tmp/replay"
cat "$tmp/replay"
sed -n '1,6p' "$tmp/replay" > "$tmp/good"
head -n 2 "$tmp/good" > "$tmp/baseline"
cp "$tmp/baseline" "$tmp/changed"
for i in {0..3}; do
    # Opposite alternating +/-1 on offsets +1 and +2.
    echo "$i 240 480 480 1200 240 240 480 0 0 31 31" >> "$tmp/baseline"
    # Add DC and scale by 2 and 3. Cross product = 240 * (4*5 - 2*3).
    echo "$i 960 1200 4800 8160 3360 960 1200 0 0 31 31" >> "$tmp/changed"
done
"$tmp/review" "$tmp/baseline" "$tmp/changed" > "$tmp/result"
[[ $(grep -Ec '^[0-3] 2.00000 3.00000 -1.00000 -1.00000 6.02060 9.54243 -33.33333 60.00000$' "$tmp/result") == 4 ]]
"$tmp/review" "$tmp/good" "$tmp/good" > "$tmp/result"
[[ $(grep -Ec ' -1.00000 -1.00000 0.00000 0.00000 0.00000 0.00000$' "$tmp/result") == 4 ]]
refuse() {
    if "$tmp/review" "$tmp/good" "$tmp/bad" >"$tmp/result" 2>"$tmp/error"; then
        exit 1
    fi
    [[ ! -s $tmp/result ]]
    grep -q '^Rejected:' "$tmp/error"
}
for start in 7 13 19 25; do
    sed -n "${start},$((start+5))p" "$tmp/replay" > "$tmp/bad"
    refuse
done
for change in '1s/240/239/' '2s/v1/v2/' '4d' '5s/^2/1/' '6p' '3s/3360/0/' \
              '3s/3360/-9223372036854775808/' '3s/4800/4801/' '4s/4800/3840/' \
              '5s/ 0 0 / 0 1 /' '6s/31$/30/' '4s/1200/non-numeric/' '3s/3360 960/3360 0/' '4s/3360 960/3360 961/' '5s/3360 960/3360 5000/'; do
    sed "$change" "$tmp/changed" > "$tmp/bad"
    refuse
done
echo 'Paired VI replay passed including 19 rejected windows.'
