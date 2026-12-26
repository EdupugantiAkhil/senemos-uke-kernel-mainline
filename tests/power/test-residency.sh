#!/usr/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
export LC_ALL=C
umask 077
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -f "$work"/{a,b,trial,out}; rmdir "$work"' EXIT
sample() {
    printf 'uke-v1\t%064d\t7.3.8-35-unstable\t%d.50\t%d\t0\n' 1 "$1" "$2"
    local i
    for i in {0..7}; do
        printf 'cpu%d.0.WFI\t%d\t%d\n' "$i" "$1" "$((1 + i * 1000 + 50 * $1))"
        printf 'cpu%d.2.silver-cluster0\t42\t100000\n' "$i"
    done
    printf 'aosd\t%d\t100000\ncxsd\t%d\t100001\n' "$2" "$2"
    printf 'adsp\t55\t%d\ncdsp\t-\t-\nwpss\t8\t28888\n' "$((9007199254740900 + $1))"
}
sample 10 5 >"$work/a"
sample 20 6 >"$work/b"
checked=0
expect() {
    local rc=0
    sed "$3" "$work/b" > "$work/trial"
    bash ./uke-residency.sh compare "$2" "$work/a" "$work/trial" > "$work/out" || rc=$?
    [[ $rc == "$1" ]] || { echo "Expected $1, got $rc for $3" >&2; exit 1; }
    if [[ $rc == 2 ]]; then [[ ! -s $work/out ]]; fi
    ((++checked))
}
expect 0 suspend ''
grep -Fxq $'elapsed_s\t10.00\tresumed\t1\tfailed\t0' "$work/out"
grep -Fxq $'cpu7.0.WFI\t10\t500\tus' "$work/out"
grep -Fxq $'adsp\t0\t10\tticks' "$work/out"
grep -Fxq $'cdsp\tunavailable' "$work/out"
expect 0 interval '1s/6\t0$/5\t0/'
expect 1 suspend '1s/6\t0$/5\t0/'
expect 1 interval '1s/0$/1/'
expect 0 interval 's/^cdsp.*/cdsp\t7\t77/'
grep -Fxq $'cdsp\tunavailable' "$work/out"
expect 0 interval 's/^adsp.*/adsp\t-\t-/'
grep -Fxq $'adsp\tunavailable' "$work/out"
for fault in '1s/0001/0002/' '1s/35-/36-/' '1s/20[.]50/10.50/' '1s/20[.]50/9.50/' \
        '1s/6\t0$/4\t0/' '1s/uke-v1/uke-v2/' '2d' '2p' '2s/cpu0/cpu8/' \
        '2s/WFI/wfi/' '2s/20/0/' '2s/1001/0/' '2s/20/2.0/' '2s/20/020/' \
        '/^adsp/s/9007199254740920/9007199254740992/' '/^adsp/d' '/^adsp/p' \
        '/^adsp/s/55/-/' 's/^cdsp.*/cdsp\t1\t-/' 's/^wpss/bad/' '2s/20/-1/' \
        '2s/$/\textra/' '2s/20/2e1/' '2s/WFI/unknown/' '3s/[.]2[.]/.0./';do
    expect 2 interval "$fault"
done
# The 7.4.0-9 RTC wake had APSS +1 and DDR +16 with no AOSD/CXSD progress.
for release in 7.4.0-9-unstable 7.4.0-16-senemos-development 7.3.9-72-senemos; do
    for f in a b; do
        sed -i "1s/uke-v1/uke-v2/;1s/7[.]3[.]8-35-unstable/$release/;s/^aosd.*/aosd\t0\t0/;s/^cxsd.*/cxsd\t0\t0/" "$work/$f"
    done
    printf 'apss\t44808\t9090035942\nddr\t0\t0\n' >>"$work/a"
    printf 'apss\t44809\t10338206897\nddr\t16\t1234006692\n' >>"$work/b"
    expect 0 suspend ''
    grep -Fxq $'suspend_counter\tapss\tadvanced' "$work/out"
    grep -Fxq $'suspend_counter\tddr\tadvanced' "$work/out"
    grep -Fxq $'suspend_counter\taosd\tstationary' "$work/out"
    grep -Fxq $'suspend_counter\tcxsd\tstationary' "$work/out"
    expect 0 suspend 's/^cxsd.*/cxsd\t-\t-/'
    grep -Fxq $'suspend_counter\tcxsd\tunavailable' "$work/out"
    expect 0 suspend 's/^aosd.*/aosd\t0\t45/'
    grep -Fxq $'suspend_counter\taosd\tpartial' "$work/out"
    expect 2 suspend '/^apss/d'
    expect 2 suspend '1s/uke-v2/uke-v1/'
    expect 2 suspend '1s/7[.]/8./'
    sample 10 5 >"$work/a"
    sample 20 6 >"$work/b"
done
printf 'PASS %d residency comparisons\n' "$checked"
