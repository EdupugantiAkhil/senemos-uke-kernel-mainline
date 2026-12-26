#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Host tests only. No wireless socket, PMIC, DSP or camera activity.
set -euo pipefail
here=$(dirname "$(realpath -e "$0")")
linux=$(realpath -e "${1:?Pass the prepared Linux tree}")
export linux
work=$(mktemp -d)
trap 'find "$work" -depth -delete' EXIT
cd "$work"
ulimit -c 0
bash "$here/radio/check.sh" "$linux"
gcc -O2 -Wall -Wextra -Werror "$here/../nan-discovery.c" -o nan-client
./nan-client --self-test
bash "$here/panel.sh"
bash "$here/thermal.sh"
cp "$here"/media/{test,restart}.c .
sed -n '/^static int fastrpc_invoke_complete(/,/^}/p' "$linux"/drivers/misc/fastrpc.c > functions.inc
sed -n '/^static void video_drain_ipp(/,/^}/p' "$linux"/drivers/media/platform/qcom/camss/camss-video.c >> functions.inc
sed -n '/^static struct fastrpc_invoke_ctx [*]$/,/^}/p' "$linux"/drivers/misc/fastrpc.c > restart.inc
for cc in gcc clang; do
 "$cc" -I"$linux" -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all -c test.c -o test.o
 gcc -fsanitize=undefined test.o -o test
 echo "$cc"
 ./test
 "$cc" -I"$linux" -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all -c restart.c -o restart.o
 gcc -fsanitize=undefined restart.o -o restart
 ./restart
done
