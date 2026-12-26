#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Verify the input policy without changing the source archive.
set -euo pipefail
umask 077
[[ $# == 1 ]]
here=$(cd "$(dirname "$0")" && pwd)
input=$(realpath -e "$1")
dir=$(mktemp -d)
trap 'find "$dir" -xdev -depth -delete' EXIT
cd "$dir"
rustc --edition 2024 -D warnings -O "$here/filter.rs" -o filter
gzip -dc "$input" >original
./filter original >/dev/null
reject() {
    if ./filter changed >/dev/null 2>reason; then
        echo "Accepted unexpected input $1" >&2
        exit 1
    fi
    grep -Fq "$1" reason
}
# Inject a previously unseen consumer of the legacy SONAME.
perl -0777 -pe 's/(usr\/bin\/kmod\0.*?libcrypto\.so\.)4\0/${1}3\0/s or die' original >changed
reject 'OpenSSL 3 reference'
cat original original >changed
reject 'src[end..]'
perl -0777 -pe 's/(usr\/lib64\/libssl\.so\.4\.0\.3\0.{16})./${1}X/s or die' original >changed
reject 'assertion'
if "$here/prepare.sh" "$input" original; then exit 1; fi
gzip -dc "$input" | cmp original -
echo 'PASS legacy consumer, extra archive, changed provider and output collision rejection'
