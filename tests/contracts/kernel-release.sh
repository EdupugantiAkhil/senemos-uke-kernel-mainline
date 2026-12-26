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
for rev in 15 16 17; do
    abi=7.4.0-$rev-senemos-development
    if (( rev == 15 )); then abi=7.4.0-15-unstable; fi
    pkg=packaging/rpm/kernel
    rpmspec --define 'pc_family senemos-uke-linux-kernel-mainline-dev' \
        --define 'pc_version 7.4.0' --define "pc_revision $rev" \
        -P "$pkg/pc-deploy-control.spec" > "$tmp/spec"
    grep -Fq "/senemos/deploy-control/$abi/verify" "$tmp/spec"
    path=usr/lib/modules/$abi
    bundle=usr/lib/senemos/kernel-updates/$abi
    mkdir -p "$tmp/$path/kernel" "$tmp/$bundle"
    echo "$abi" > "$tmp/$path/kernel/test"
    (cd "$tmp/$path"; sha256sum kernel/test) > "$tmp/$bundle/modules.sha256"
    (cd "$tmp"; sha256sum "$path/kernel/test") > "$tmp/inventory"
    bash "$pkg/deploy-control/verify-installed" "$tmp" "$abi" "$tmp/inventory"
    if bash "$pkg/deploy-control/verify-installed" "$tmp" "$abi-extra" "$tmp/inventory" 2>/dev/null; then exit 1; fi
done
ctl=packaging/rpm/kernel/deploy-control
for nvr in 7.3.8-35 7.3.9-72 7.4.0-15 7.4.0-16 7.4.0-17; do
    krel=$(bash "$ctl/dev-release.sh" "$nvr")
    case $nvr in
        7.4.0-16|7.4.0-17) test "$krel" = "$nvr-senemos-development" ;;
        *) test "$krel" = "$nvr-unstable" ;;
    esac
    sed -e "s/@VERSION@/${nvr%-*}/g" -e "s/@TAG@/${krel#"$nvr"-}/g" \
        -e "s/@REV@/${nvr#*-}/g" -e 's/@ID@/12345678/g' -e "s/@MEMBERS@/$(printf %064d 1)/g" \
        "$ctl/deploy-control.spec.in" >"$tmp/worker.spec"
    rpmspec -P "$tmp/worker.spec" >"$tmp/worker"
    grep -Fq "/senemos/deploy-control/$krel/verify" "$tmp/worker"
done
for bad in '7.4.0-01' '7.4.0-16-devel' '7.4.0-16.fc46' '7.4.0-4294967296'; do
    if bash "$ctl/dev-release.sh" "$bad"; then exit 1; fi
done
