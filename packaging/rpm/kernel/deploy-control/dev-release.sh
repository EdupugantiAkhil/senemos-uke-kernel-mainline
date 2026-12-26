#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Only for the Dev companion, including replay of earlier signed builds.
set -eu
[[ $# == 1 && $1 =~ ^7[.](3[.][89]|4[.]0)-([1-9][0-9]{0,9})$ ]] || exit 2
revision=${BASH_REMATCH[2]}
(( revision <= 4294967295 )) || exit 2
if [[ $1 == 7.4.0-* ]] && (( revision >= 16 )); then
    printf '%s-senemos-development\n' "$1"
else
    printf '%s-unstable\n' "$1"
fi
