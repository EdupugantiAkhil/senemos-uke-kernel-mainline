#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Compile the actual request, input and completion paths against a host peer.
set -euo pipefail
ulimit -c 0
root=$(realpath -e "$1")
here=$(dirname "$(realpath -e "$0")")
media=$root/drivers/media/platform/qcom
src=$media/sm7675-eva-platform.c
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
grep -q '^static long sm7675_eva_motion_ioctl(' "$src" || { echo 'Missing motion request path' >&2; exit 1; }
mkdir linux
# Always test the candidate ABI, even with older headers installed on the host.
cp "$root/include/uapi/linux/uke-eva.h" linux/
sed -n '/^struct sm7675_eva_dme_stats {/,/^};/p
        /^struct sm7675_eva_input {/,/^};/p
        /^#define UKE_EVA_DME_.*OFFSET/p
        /^#define UKE_EVA_TEST_.*BYTES/p
        /^#define UKE_EVA_TEST_\(WIDTH\|HEIGHT\)/p
        /^#define UKE_EVA_DME_MATRIX_WORDS/p' "$src" >types.inc
sed -n '/^static void sm7675_eva_read_dme_stats(/,/^}/p
        /^static void sm7675_eva_copy_plane(/,/^static int sm7675_eva_test_dme(/{ /^static int sm7675_eva_test_dme(/!p; }
        /^static int sm7675_eva_check_motion(/,/^static int sm7675_eva_motion_open(/{ /^static int sm7675_eva_motion_open(/!p; }' "$src" >motion.inc
if grep -q '^#define UKE_EVA_ESTIMATE_MOTION_DMABUF' linux/uke-eva.h; then
    sed -n '/^struct uke_eva_dme_dma_region {/,/^};/p
            /^struct uke_eva_dme_dma_image {/,/^};/p
            /^struct uke_eva_dme_dma_pair {/,/^};/p' "$media/uke-eva-dma.h" >pair.inc
    sed -n '/^static struct uke_eva_dme_buffer$/,/^}/p
            /^static int eva_dma_source_extent(/,/^}/p
            /^static void eva_dma_drop_import(/,/^}/p
            /^static int eva_dma_import_source(/,/^}/p
            /^int uke_eva_dma_import_pair(/,/^}/p
            /^static void eva_dma_free_dme_pair(/,/^}/p
            /^int uke_eva_dma_prepare_dme_pair(/,/^}/p
            /^int uke_eva_dma_dme_pair_frame(/,/^}/p' "$media/uke-eva-dma.c" >imports.inc
    sed -n '/^static int sm7675_eva_start(/,/^}/p' "$src" >start.inc
fi
for cc in gcc clang; do
    "$cc" -std=gnu11 -O2 -Wall -Werror -UNDEBUG -I. -I"$media" \
        -fsanitize=address,undefined -fno-sanitize-recover=all -c "$here/pc-eva-motion.c" -o test.o
    gcc -fsanitize=address,undefined test.o -o test
    ./test
done

export LC_ALL=C
head -c 460800 /dev/zero | tr '\0' A >one
head -c 460800 /dev/zero | tr '\0' B >two
cat one two >pair
cat pair one >extra
client_failure() {
    local error=$1 mode=$2 input=$3 rc=0
    shift 3
    EVA_CASE=$mode ./client "$@" <"$input" >out 2>err || rc=$?
    test "$rc" = "$error" && test ! -s out && test -s err || { cat err >&2; exit 1; }
}
for cxx in g++ clang++; do
    "$cxx" -std=c++17 -O2 -Wall -Wextra -Werror -UNDEBUG \
        "$here/pc-eva-translation.cpp" -o translation
    ./translation
    ./translation fixture >translated
    "$cxx" -std=c++17 -O2 -Wall -Wextra -Werror -UNDEBUG -I. \
        "$here/../../tests/media/eva-motion.cpp" "$here/pc-eva-motion-client.cpp" \
        -Wl,--wrap=ioctl -Wl,--wrap=open -o client
    EVA_CASE=success ./client 640 480 <pair >out
    test "$(cat out)" = 'domain=320x240 flags=00000001 1 0 -8 0 1 -4 0 0 1'
    EVA_CASE=success ./client 640 480 --pixels <pair >out
    test "$(cat out)" = 'pixels=640x480 flags=00000001 1 0 -16 0 1 -8 0 0 1'
    EVA_CASE=perspective ./client 640 480 --pixels <pair >out
    test "$(cat out)" = 'pixels=640x480 flags=00000001 0.921875 0.5 63 -0.05859375 1 -26.75 0.000244140625 0 1.078125'
    EVA_CASE=translated ./client 640 480 --translation <translated >out
    test "$(cat out)" = 'translation=640x480 dx=-14 dy=-10 support=48/48'
    EVA_CASE=translated ./client 640 480 --sparse-flow <translated >out
    grep -Fxq 'sparse=640x480 points=48' out
    awk 'NR>1 && (NF!=4 || $3!=-14 || $4!=-10) {bad=1} END{exit bad || NR!=49}' out
    client_failure 2 no-open pair 640 480 --dmabuf 3 4 --sparse-flow
    client_failure 1 success pair 640 480 --sparse-flow
    client_failure 1 denied translated 640 480 --sparse-flow
    client_failure 2 no-open pair 640 480 --dmabuf 3 4 --translation
    client_failure 2 no-open pair 640 480 --pixels --translation
    client_failure 1 success pair 640 480 --translation
    client_failure 1 denied translated 640 480 --translation
    for mode in failure invalid domain nan divisor crossing overflow; do
        client_failure 1 "$mode" pair 640 480 --translation
        client_failure 1 "$mode" pair 640 480 --sparse-flow
    done
    client_failure 2 no-open pair 640 480 --unknown
    client_failure 1 crossing pair 640 480 --pixels
    client_failure 1 overflow pair 640 480 --pixels
    client_failure 2 no-open pair 640x 480
    client_failure 2 no-open pair 640 720
    client_failure 2 no-open one 640 480
    client_failure 2 no-open extra 640 480
    for mode in denied failure invalid domain nan divisor; do
        client_failure 1 "$mode" pair 640 480
    done
    echo "$cxx EVA client: frame order, raw and pixel transforms and 13 rejection cases passed"
    if grep -q '^#define UKE_EVA_ESTIMATE_MOTION_DMABUF' linux/uke-eva.h; then
        EVA_CASE=direct ./client 3840 2160 --dmabuf 3 4 --pixels 3<one 4<two </dev/null >out
        test "$(cat out)" = 'pixels=3840x2160 flags=00000001 1 0 -16 0 1 -8 0 0 1'
        client_failure 3 retained /dev/null 3840 2160 --dmabuf 3 4 3<one 4<two
        grep -Fq 'Quarantine' err
        client_failure 2 no-open /dev/null 3840 2160 --dmabuf 3 3 3<one
        client_failure 2 no-open /dev/null 3840 2160 --dmabuf 3 4 3<one 4<&-
        client_failure 2 no-open /dev/null 3840 2160 --dmabuf -1 4 4<two
        echo "$cxx EVA client: padded UHD DMA-BUF, descriptor and quarantine checks passed"
    fi
done
