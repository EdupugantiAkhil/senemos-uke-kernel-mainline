#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the same Rust policy and C event/accounting functions without hardware.
set -euo pipefail
here=$(dirname "$(realpath -e "$0")")
src=$(realpath -e "${1:?Linux tree required}")
testdir=$(mktemp -d)
trap 'find "$testdir" -depth -delete' EXIT
cd "$testdir"
sed -n '/^enum uke_mobile_event {/,/^};/p; /^#define UKE_M_/p; /^u[36][24] uke_mobile_/p' \
    "$src/include/linux/soc/qcom/uke-mobile.h" >abi.h
sed -n '/^#define DISPLAY_KNOWN/,/^static ssize_t policy_show/{ /^static ssize_t policy_show/!p; }' \
    "$src/drivers/soc/qcom/uke-mobile.c" >engine.h
ssc="$src/drivers/iio/common/uke-ssc"
grep -E '^#define UKE_SSC_(BATCH_MAX_US|EVENTS_MAX) ' "$ssc/uke-ssc-protocol.h" >>abi.h
sed -n '/^static int ssc_batch_check(/,/^}/p; /^static u32 ssc_mobile_period(/,/^}/p' "$ssc/uke-ssc-iio.c" >batch.h
grep '^#define IBS_HOST_TX_IDLE_TIMEOUT_MS' "$src/drivers/bluetooth/hci_qca.c" >>abi.h
sed -n '/if (qca->uke_ibs) {/,/^\s*}$/p' "$src/drivers/bluetooth/hci_qca.c" >ibs.h
# Compile the same three background budget decisions for both test targets.
sed -n '/^static inline bool uke_mobile_deep_quiet/,/^}/p' \
    "$src/include/linux/soc/qcom/uke-mobile.h" >>abi.h
sed -n '/^\s*if (!sysctl_compaction_proactiveness) {$/,/^\s*}$/p' "$src/mm/compaction.c" >compact.h
sed -n '/^\s*if (progress_max > HPAGE_PMD_NR &&/,/^\s*}$/p' "$src/mm/khugepaged.c" >huge.h
sed -n '/^\s*if (win > 1 && !hits && uke_mobile_deep_quiet/,/^\s*}$/p' "$src/mm/swap_state.c" >swap.h
for part in compact.h huge.h swap.h; do
    [[ $(grep -c 'uke_mobile_event(' "$part") == 1 ]]
done
if [[ -n ${2:-} ]]; then
    # Link the matching Kbuild Rust object into the guest test. No target
    # executable or object is loaded into the host.
    : "${SENEMOS_ARM64_ROOT:?Cross sysroot required}"
    clang --target=aarch64-redhat-linux --sysroot="$SENEMOS_ARM64_ROOT" \
        -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-variable \
        -O2 -I. -Dmain=uke_mobile_test -c "$here/mobile-policy.c" -o "$2"
    exit 0
fi
rustc --edition=2021 --crate-type lib --emit=obj -Copt-level=2 -Cpanic=abort \
    "$src/drivers/soc/qcom/uke_mobile_policy.rs" -o policy.o
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-variable \
    -fsanitize=undefined -fno-sanitize-recover=all -I. "$here/mobile-policy.c" policy.o -o policy
./policy
