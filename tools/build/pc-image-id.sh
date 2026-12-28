#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Local build identity. Keep the existing image/RPM checksums interoperable.
# The caller supplies an independently retained identity when verifying.
set -euo pipefail
export LC_ALL=C
digest() { sha256sum | cut -d' ' -f1; }
tree_digest() {
    # Also cover prepared sources without Git metadata and local additions.
    tar --format=gnu --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
        --hard-dereference --exclude=.git -C "$1" -cf - . | digest
}
inputs() {
    local linux=$1 seed=$2 scripts=$3 revision=unversioned driver root source_digest init_digest seed_digest
    root=$(dirname "$(dirname "$scripts")")
    if [[ -e $linux/.git ]] && command -v git >/dev/null; then
        revision=$(git --no-optional-locks -C "$linux" rev-parse --verify HEAD)
        [[ $revision =~ ^([a-f0-9]{40}|[a-f0-9]{64})$ ]]
    fi
    driver=$(tree_digest "$scripts")
    source_digest=$(tree_digest "$linux")
    seed_digest=$(digest <"$seed")
    printf 'linux_revision=%s\n' "$revision"
    printf 'linux_sha256=%s\n' "$source_digest"
    printf 'tools_sha256=%s\n' "$driver"
    if [[ -d $root/boot/initramfs/xz ]]; then
        init_digest=$(tree_digest "$root/boot/initramfs/xz")
        printf 'initramfs_tools_sha256=%s\n' "$init_digest"
    fi
    printf 'seed_sha256=%s\n' "$seed_digest"
}
outputs() {
    local release=$1 path
    local -a files=(Image sm7675-xiaomi-uke.dtb System.map Module.symvers config kernel.release modules.tar.zst signing_key.x509)
    [[ $release =~ ^7[.]4[.]0-(uke-local|[1-9][0-9]{0,9}-senemos-development)$ ]]
    if [[ -e boot-initramfs.cpio.xz || -L boot-initramfs.cpio.xz ]]; then files+=(boot-initramfs.cpio.xz); fi
    for path in "${files[@]}" SHA256SUMS; do [[ -f $path && ! -L $path ]]; done
    printf '%s\n' "$release" | cmp - kernel.release
    sha256sum "${files[@]}" | cmp - SHA256SUMS
    printf 'release=%s\n' "$release"
    cat SHA256SUMS
}
case "${1:-}" in
    inputs)
        [[ $# == 5 ]]
        inputs "$2" "$3" "$4" >"$5"
        if grep -q '=$' "$5"; then exit 1; fi
        ;;
    record)
        [[ $# == 4 && -s $4 ]]
        cd "$2"
        [[ ! -e BUILD-IDENTITY && ! -L BUILD-IDENTITY ]]
        { echo 'senemos-local-image-v1'; cat "$4"; outputs "$3"; } >BUILD-IDENTITY
        digest <BUILD-IDENTITY
        ;;
    verify)
        [[ $# == 4 && $4 =~ ^[a-f0-9]{64}$ ]]
        cd "$2"
        [[ -f BUILD-IDENTITY && ! -L BUILD-IDENTITY && $(digest <BUILD-IDENTITY) == "$4" ]]
        grep -Fxq 'senemos-local-image-v1' BUILD-IDENTITY
        outputs "$3" | cmp - <(sed -n '/^release=/,$p' BUILD-IDENTITY)
        ;;
    *) echo "Usage: $0 verify DIRECTORY EXPECTED_RELEASE RECORDED_SHA256" >&2; exit 2 ;;
esac
