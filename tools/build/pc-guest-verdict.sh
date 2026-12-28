#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Classify only the selected guest serial log. No outcome proves a tablet boot.
set -euo pipefail
export LC_ALL=C
[[ $# == 2 && -f $1 && ! -L $1 && $2 =~ ^7[.]4[.]0-[1-9][0-9]*-(unstable|senemos-development)$ ]] || exit 64
awk -v release="$2" '
    /Kernel panic|Oops:|BUG:|Initramfs unpacking failed|Failed to execute .*init/ { fatal=1 }
    /Press Enter for system maintenance|[Yy]ou are in emergency mode|Reached target .*Emergency Mode|Started Emergency Shell/ { rescue=1 }
    /Linux version / { version=index($0, "Linux version " release " ") > 0; phase=0; boots++ }
    version && index($0, "handing PID 1 to Linux (linux)") { phase=1 }
    phase == 1 && /Switch Root/ { phase=2 }
    phase == 2 && /fedora login:/ { phase=3 }
    END {
        if (fatal) { print "guest-fault"; exit 1 }
        if (rescue) { print "maintenance"; exit 2 }
        if (version && boots==1 && phase==3) { print "fedora-login"; exit 0 }
        print "incomplete"; exit 3
    }
' "$1"
