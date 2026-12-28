#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Host-only regression. Extract the real PSI paths and exercise them with two
# simulated CPUs, optional group ancestry and a deterministic scheduler clock.
# No direct IO, real-time policy, trace events, or kernel installation.
set -euo pipefail
export LC_ALL=C
umask 077
src=${1:?pass the prepared Linux source directory}
expected=${2:-correct}
case $expected in correct|regression|delay-only) ;; *) exit 2 ;; esac
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
stats=$src/kernel/sched/stats.h
types=$src/include/linux/psi_types.h
psi=$src/kernel/sched/psi.c
core=$src/kernel/sched/core.c
fair=$src/kernel/sched/fair.c
grep -Fq 'dequeue_task(rq, p, DEQUEUE_SLEEP | DEQUEUE_DELAYED);' "$core"
grep -Fq 'dequeue_task(rq, p, DEQUEUE_SLEEP | DEQUEUE_DELAYED | DEQUEUE_NOCLOCK);' "$fair"
grep -Fq '__dequeue_task(rq, task_of(se), DEQUEUE_SLEEP | DEQUEUE_DELAYED);' "$fair"
grep -Fq 'SCHED_FEAT(DELAY_DEQUEUE, true)' "$src/kernel/sched/features.h"
# The declarations, flags, accounting logic and error checks come from the
# supplied source tree. Substitute only task/group storage and OS plumbing.
{
    sed -n '/^enum psi_task_count {/,/^#define PSI_ONCPU/p' "$types"
    grep -E '^#define (DEQUEUE|ENQUEUE)_' "$src/kernel/sched/sched.h"
} > "$work/bits.h"
{
    sed -n '/^static u32 test_states(/,/^}/p; /^static void record_times(/,/^#ifdef CONFIG_IRQ_TIME_ACCOUNTING/{ /^#ifdef CONFIG_IRQ_TIME_ACCOUNTING/!p; }' "$psi"
    sed -n '/^static inline void psi_enqueue(struct task_struct \*p, int flags)/,/^static inline void psi_sched_switch(/{ /^static inline void psi_sched_switch(/!p; }' "$stats"
} > "$work/extracted.h"
for f in test_states record_times psi_group_change psi_flags_change psi_task_change psi_task_switch psi_enqueue psi_dequeue psi_ttwu_dequeue; do
    grep -Eq "^[^[:space:]]+.* $f\\(" "$work/extracted.h"
done
compiler=${CC:-cc}
script=$(cd -- "$(dirname -- "$0")" && pwd)
for cgroups in 0 1; do
    options=(-std=gnu11 -Wall -Wextra -Werror -O2 -I"$work" -DCONFIG_IRQ_TIME_ACCOUNTING=1)
    options+=(-DCONFIG_CGROUPS=1 -DTEST_GROUPS="$cgroups")
    if [[ ${SANITIZE:-0} == 1 ]]; then
        options+=(-O1 -g -fno-omit-frame-pointer -fsanitize=undefined,address -fno-sanitize-recover=all)
    fi
    "$compiler" "${options[@]}" "$script/psi-delay-check.c" -o "$work/lifecycle"
    "$work/lifecycle" "$expected"
done
