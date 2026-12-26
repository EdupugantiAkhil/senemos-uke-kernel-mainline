#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the shipping one-shot callbacks in memory without a sound device.
set -euo pipefail
export LC_ALL=C
src=${1:?Pass the prepared uke-fs19xx-runtime.c}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

awk '
    /^static int fs19xx_probe_(get|put)\(/ { keep=1; n++ }
    keep { print }
    keep && /^}/ { keep=0 }
    END { if (n != 2 || keep) exit 1 }
' "$src" >"$tmp/callbacks.inc"
awk '
    /\.name = "FS19xx Probe Next Prepare",/ { keep=1; n++ }
    keep && /^[[:space:]]*\},/ { keep=0; next }
    keep { print }
    END { if (n != 1 || keep) exit 1 }
' "$src" >"$tmp/element.inc"

cat >"$tmp/check.c" <<'C'
#include <assert.h>
#include <errno.h>
#include <linux/capability.h>
#include <sound/asound.h>
#include <stdbool.h>
#include <stdio.h>

enum { UKE_FS_READY = 1 };
struct q6apm_fs19xx {
    int lock;
    bool admitted, removing, owner, probe_armed;
    unsigned int probe_generation;
    struct { bool calibrated; int status; } data;
};
struct q6apm { struct q6apm_fs19xx *fs19xx; };
struct snd_soc_component { struct q6apm *dev; };
struct snd_kcontrol { struct snd_soc_component *component; };
static bool privileged;
static int fs19xx_guard_lock;
static struct { bool faulted, mode; unsigned int generation; } fs19xx_guard;

#define snd_kcontrol_chip(ctl) ((ctl)->component)
#define dev_get_drvdata(p) (p)
#define guard(type) check_lock
#define spin_lock_irqsave(p, f) do { assert(!*(p)); *(p) = 1; (f) = 1; } while (0)
#define spin_unlock_irqrestore(p, f) do { assert(*(p) && (f)); *(p) = 0; } while (0)
static void check_lock(const int *p) { assert(p); }
static bool capable_noaudit(int cap) { assert(cap == CAP_SYS_RAWIO); return privileged; }
#include "callbacks.inc"

enum { snd_ctl_boolean_mono_info = 1 };
static const struct {
    const char *name;
    unsigned int access, info;
    int (*get)(struct snd_kcontrol *, struct snd_ctl_elem_value *);
    int (*put)(struct snd_kcontrol *, struct snd_ctl_elem_value *);
} element = {
#include "element.inc"
};

int main(void)
{
    struct q6apm_fs19xx fs = {};
    struct q6apm apm = { .fs19xx = &fs };
    struct snd_soc_component component = { .dev = &apm };
    struct snd_kcontrol ctl = { .component = &component };
    struct snd_ctl_elem_value v = {};
    long *value = &v.value.integer.value[0];

    assert(element.info == snd_ctl_boolean_mono_info);
    assert(element.access == (SNDRV_CTL_ELEM_ACCESS_READWRITE |
                              SNDRV_CTL_ELEM_ACCESS_VOLATILE |
                              SNDRV_CTL_ELEM_ACCESS_INACTIVE));

    assert(element.put(&ctl, &v) == -EPERM);
    *value = 1;
    assert(element.put(&ctl, &v) == -EPERM && !fs.probe_armed);
    privileged = true;
    assert(element.put(&ctl, &v) == -ENODEV);
    fs.admitted = true;
    fs.removing = true;
    assert(element.put(&ctl, &v) == -ENODEV);
    fs.removing = false;
    *value = 2;
    assert(element.put(&ctl, &v) == -EINVAL);
    *value = 1;
    fs.data.status = UKE_FS_READY;
    assert(element.put(&ctl, &v) == -EBUSY);
    fs.data.calibrated = true;
    fs.owner = true;
    assert(element.put(&ctl, &v) == -EBUSY);
    fs.owner = false;
    fs19xx_guard.mode = true;
    assert(element.put(&ctl, &v) == -EIO);
    fs19xx_guard.mode = false;
    fs19xx_guard.faulted = true;
    assert(element.put(&ctl, &v) == -EIO && !fs.probe_armed);
    fs19xx_guard.faulted = false;
    fs19xx_guard.generation = 41;
    assert(element.put(&ctl, &v) == 1 && fs.probe_armed && fs.probe_generation == 41);
    assert(element.put(&ctl, &v) == 0);
    privileged = false;
    assert(element.get(&ctl, &v) == 0 && *value == 0);
    assert(element.put(&ctl, &v) == -EPERM && fs.probe_armed);
    privileged = true;
    assert(element.get(&ctl, &v) == 0 && *value == 1);
    *value = 0;
    assert(element.put(&ctl, &v) == 1 && !fs.probe_armed);
    assert(!fs19xx_guard_lock);
    puts("FS19xx one-shot probe: inactive mixer state, privileged command and guard checks passed.");
}
C
"${CC:-gcc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=all "$tmp/check.c" -o "$tmp/check"
"$tmp/check"
