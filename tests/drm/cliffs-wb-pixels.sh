#!/usr/bin/bash
# SPDX-License-Identifier: MIT
# Verify a synthetic, tightly pitched XR24 modetest SMPTE dump before reuse.
# Digests cover every visible byte for libdrm 2.4.124 util_fill_pattern with
# unused X forced uniformly to 0 or 255. Other X layouts require RGB review.
check_wb_pixels() {
    local mode=$1 frame=$2 need size hash
    case "$mode" in
        1280x720|1920x1080|3840x2160) ;;
        *) return 2 ;;
    esac
    need=$(( ${mode%x*} * ${mode#*x} * 4 ))
    [[ -f $frame && ! -L $frame ]] || return 2
    size=$(stat -c %s -- "$frame") || return 2
    (( size >= need && size < need + 65536 )) || return 2
    hash=$(head -c "$need" -- "$frame" | sha256sum) || return 2
    case "$mode:${hash%% *}" in
        1280x720:9d63153d20602aa88da3d96c56c5fc91e7f5040e2d8ebbdccb0a67e586815d74|1280x720:354f54e898737cd656385a42e028f97c58e12f2f6915b864f65427782b1ac79a) ;;
        1920x1080:4fe446523861e20a635dfffbb967312c287d11ffdadea4f23bc675e26763ecde|1920x1080:c06458f12be314bd681bbddfaea0050c764890764bc51549eb11ec0fbe4eee5f) ;;
        3840x2160:ff91c480cc3cf2961dd5ce43dbabcc9a6bf3d6dbbbe40a8fb2f78681c05a87ff|3840x2160:2c48f3d547c0c9cf4ec5ddb366cc7caccc84c8dfb0ab4067f102e45c8b2dc325) ;;
        *) echo "Unmatched $mode XR24 SMPTE frame" >&2; return 1 ;;
    esac
    printf 'Verified %s XR24 SMPTE pixels=%d\n' "$mode" "$((need / 4))"
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    set -euo pipefail
    check_wb_pixels "${1:?mode}" "${2:?synthetic frame}"
fi
