#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Inputs are the full patched source tree and the existing kernel RPM SOURCES.
set -euo pipefail
ulimit -c 0
here=$(dirname "$(realpath -e "$0")")
kernel=$(realpath -e "$1")
assets=$(realpath -e "$2")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
(cd "$assets"; sha256sum --strict -c "$here/fixtures.sha256")
bash "$here/check-lifecycle.sh" "$kernel"
cumulative=0
synx=0
patches="$here/../.."
io_layer="$patches/platform/camss-fastrpc-7.4.0"
gem_layer="$patches/drm/msm/gem-dma-buf-7.4.0"
for layer in "$io_layer" "$gem_layer"; do
    if [[ $layer == "$io_layer" ]] &&
       grep -q "^#define FASTRPC_IOCTL_INVOKE_COMPLETE" "$kernel/include/uapi/misc/fastrpc.h"; then
        manifest=cumulative-io.sha256
        if grep -q "^#define FASTRPC_IOCTL_INVOKE_ASYNC" "$kernel/include/uapi/misc/fastrpc.h"; then
            manifest=synx.sha256
            if grep -q "^static enum uke_rpc_op fastrpc_uke_op(" "$kernel/drivers/misc/fastrpc.c"; then
                manifest=listener.sha256
            fi
            synx=1
        fi
        (cd "$kernel"; sha256sum --strict -c "$here/$manifest")
        if ((synx)); then
            bash "$here/check-synx.sh" "$kernel"
            if [[ $manifest == listener.sha256 ]]; then
                bash "$here/check-listener.sh" "$kernel"
            fi
        fi
        mkdir "$tmp/io"
        cp "$layer"/{pc-camera.c,pc-rpc.c,check.sh} "$tmp/io/"
        layer="$tmp/io"
        (cd "$layer"; git apply --whitespace=error "$here/cumulative-io.patch")
        cumulative=1
    else
        (cd "$kernel"; sha256sum --strict -c "$layer/postimage.sha256")
    fi
    bash "$layer/check.sh" "$kernel"
done
cd "$tmp"
tar -xJf "$assets/uke-fastrpc-controllers-738.tar.xz" uke-fastrpc-ready-738
(cd uke-fastrpc-ready-738
 git apply --whitespace=error "$here/fastrpc-fixture.patch"
 if ((cumulative)); then git apply --whitespace=error "$here/cumulative-rpc.patch"; fi
 if ((synx)); then git apply --whitespace=error "$here/synx-rpc.patch"; fi
 bash test-ready.sh "$kernel")
tar -xJf "$assets/uke-oss-runtime-738.tar.xz" uke-oss-runtime-738/gem.{h,inc} uke-oss-runtime-738/gem-summary.c
cd uke-oss-runtime-738
src=$kernel/drivers/gpu/drm/msm
{
    cat gem.h
    echo '#define drm_WARN_ON_ONCE(dev, cond) (cond)'
    echo '#define drm_gem_is_imported(obj) false'
    sed -n '/^static int sync_for_device(/,/^}/p; /^static void sync_for_cpu(/,/^}/p; /^static struct page \*\*get_pages(/,/^}/p; /^static void put_pages(/,/^}/p' "$src/msm_gem.c"
    cat gem.inc
} > lifecycle.c
sed 's/\bpages\b/sgt/g' gem-summary.c > summary.c
{
    sed -n '/^static inline bool is_resident(/,/^}/p' "$src/msm_gem.h"
    sed -n '/^static int msm_gem_summary_show(/,/^}/p' "$src/msm_debugfs.c"
} > summary-under-test.h
for test in lifecycle summary; do
    "${CC:-gcc}" -O2 -Wall -Werror -std=gnu11 -UNDEBUG -fsanitize=undefined \
        -fno-sanitize-recover=all "$test.c" -o "$test"
    "./$test"
done
