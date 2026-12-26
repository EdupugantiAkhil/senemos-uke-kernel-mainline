#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise channel parsing without using the host's kernel or a device.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp"/{sys/firmware/devicetree/base,proc/sys/kernel}
printf 'xiaomi,uke\0qcom,sm7675\0' > "$tmp/sys/firmware/devicetree/base/compatible"
g++ -std=c++17 -Wall -Wextra -Werror boot/image/boot-status.cpp -o "$tmp/status"
for release in 7.4.0-15-unstable 7.4.0-16-senemos-development 7.3.9-72-senemos \
               7.4.0-0-senemos-development 7.3.9-072-senemos 7.4.0-16-unstable-senemos \
               7.4.0-16.fc46-senemos-development 7.4.0-16-senemos-development-old; do
    case "$release" in
        7.4.0-15-unstable|7.4.0-16-senemos-development|7.3.9-72-senemos) expected=true ;;
        *) expected=false ;;
    esac
    echo "$release" > "$tmp/proc/sys/kernel/osrelease"
    "$tmp/status" --root "$tmp" --identity > "$tmp/out" || test "$?" = 2
    jq -e --argjson expected "$expected" '.selected_kernel_release == $expected' "$tmp/out" >/dev/null
done
cp tools/build/interrupt.rs "$tmp/"
for parser in link-unified-image prepare-android-first-stage; do
    cp "tools/build/$parser.rs" "$tmp/test.rs"
    if [[ $parser == link-unified-image ]]; then
        echo 'fn valid_release(s: &str) -> bool { release_parts(s).is_some() }' >> "$tmp/test.rs"
    fi
    cat >> "$tmp/test.rs" <<'RS'
#[test]
fn channel_release() {
    for tag in ["-unstable", "-senemos", "-senemos-development"] {
        assert!(valid_release(&format!("7.4.0-16{tag}")));
        for bad in ["7.4.0-016", "7.4.0-0", "7.4.0-16.fc46", "7.4.0-16-unstable"] {
            assert!(!valid_release(&format!("{bad}{tag}")));
        }
    }
}
RS
    rustc --edition 2021 --test "$tmp/test.rs" -o "$tmp/parser"
    "$tmp/parser" channel_release
done
