#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise argument forwarding and rollback without a prepared kernel.
set -euo pipefail
runner=$(realpath -e "$(dirname "$0")/../../build/host/with-patch-layer")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir 'kernel tree' layer
printf 'before\n' >'kernel tree/value'
(cd 'kernel tree' && sha256sum value) >layer/preimages.sha256
printf 'after\n' | sha256sum | sed 's/  -$/  value/' >layer/postimages.sha256
mkdir layer/patches
cat >layer/patches/change.patch <<'PATCH'
diff --git a/value b/value
--- a/value
+++ b/value
@@ -1 +1 @@
-before
+after
PATCH
echo patches/change.patch >layer/series
(cd layer && sha256sum series patches/change.patch preimages.sha256 postimages.sha256 >SHA256SUMS)

check_restore() {
    local expected=$1 rc=0
    shift
    "$runner" "$@" 'kernel tree' layer bash -c \
        '[[ $(<value) == after && "$1" == "child argument" ]] || exit 99
         exit "$2"' _ 'child argument' "$expected" || rc=$?
    [[ $rc == "$expected" ]]
    (cd 'kernel tree' && sha256sum -c --strict --quiet ../layer/preimages.sha256)
}
check_restore 0
check_restore 17
check_restore 0 --profile ufs-mcq
check_restore 17 --profile ufs-mcq
