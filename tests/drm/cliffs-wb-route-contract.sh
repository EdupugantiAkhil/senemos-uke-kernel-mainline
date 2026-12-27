#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# PC-only synthetic inventories. Never probe a device.
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$(realpath -e "$0")")"
resolver=$PWD/cliffs-wb-route.awk
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -xdev -delete' EXIT
cd "$tmp"
cat >before <<'DATA'
plane[57]: plane-0
 crtc=crtc-0
 fb=167
plane[93]: plane-1
 crtc=(null)
 fb=0
crtc[171]: crtc-0
 enable=1
 active=1
crtc[172]: crtc-1
 enable=0
 active=0
connector[60]: DSI-1
 crtc=crtc-0
connector[62]: DP-1
 crtc=(null)
connector[69]: Writeback-1
 crtc=(null)
connector[74]: Writeback-2
 crtc=(null)
DATA
cat >modes <<'DATA'
Encoders:
35 171 DSI 0x00000001 0x00000001
68 0 Virtual 0x0000000f 0x00000011
73 0 Virtual 0x0000000f 0x00000023
Connectors:
60 35 connected DSI-1 0x0 1 35
62 0 disconnected DP-1 0x0 0 40
69 0 unknown Writeback-1 0x0 0 68
  72 WRITEBACK_OUT_FENCE_PTR:
    value: 0
  70 WRITEBACK_FB_ID:
    value: 0
  71 WRITEBACK_PIXEL_FORMATS:
    value:
      58523234415232344e563132
74 0 unknown Writeback-2 0x0 0 73
  72 WRITEBACK_OUT_FENCE_PTR:
    value: 0
  70 WRITEBACK_FB_ID:
    value: 0
  71 WRITEBACK_PIXEL_FORMATS:
    value:
      5852323441523234
CRTCs:
171 167 (0,0) (3200x2136)
172 0 (0,0) (0x0)
Planes:
57 171 167 0,0 0,0 0 0x000000ff
93 0 0 0,0 0,0 0 0x000000ff
  formats: AR24 XR24 RG16
  9 type:
    flags: immutable enum
    enums: Overlay=0 Primary=1 Cursor=2
    value: 1
DATA
cp before after
resolve() { awk -f "$resolver" before modes after; }
[[ $(resolve) == '69 172 93' ]]
# IDs can all change after a reboot. Never carry a previous selection.
sed -i 's/172/214/g;s/93/112/g;s/69/87/g' before modes after
[[ $(resolve) == '87 214 112' ]]
n=0
reject() {
    cp "$1" original
    sed -i "$2" "$1"
    ! cmp -s original "$1" || exit 1
    if resolve >result 2>err || [[ -s result ]]; then
        echo "Unexpected route for $1 $2" >&2
        exit 1
    fi
    mv original "$1"
    ((++n))
}
for state in before after; do
    reject "$state" 's/214/215/'
    reject "$state" 's/plane-1/plane-9/'
    reject "$state" 's/active=0/active=1/'
    reject "$state" 's/enable=0/enable=1/'
    reject "$state" 's/fb=0/fb=13/'
    reject "$state" '0,/crtc=(null)/s//crtc=crtc-0/'
    reject "$state" 's/crtc=crtc-0/crtc=crtc-1/'
    reject "$state" '/Writeback-2/,$s/crtc=(null)/crtc=crtc-0/'
    reject "$state" '/Writeback-1/d'
    reject "$state" '/active=0/p'
done
reject modes 's/4e563132//'
reject modes 's/5852323441523234$/58523234415232344e563132/'
reject modes 's/Virtual 0x0000000f/Virtual 0x00000001/'
reject modes 's/112 0 0/112 0 4/'
reject modes 's/214 0 (0,0)/214 12 (0,0)/'
reject modes 's/0x000000ff/0x00000001/'
reject modes 's/Primary=1/Primary=9/'
reject modes 's/value: 1/value: 0/'
reject modes 's/ XR24 / XB24 /'
reject modes 's/disconnected DP-1/connected DP-1/'
reject modes '/WRITEBACK_OUT_FENCE_PTR/d'
reject modes '/WRITEBACK_FB_ID/d'
reject modes 's/0 unknown Writeback/171 unknown Writeback/'
reject modes 's/0x0 0 68/0x0 0 73/'
reject modes 's/87 0 unknown/88 0 unknown/'
reject modes '/214 0 (0,0)/p'
reject modes 's/value: 0/value: 16/'
reject modes '/CRTCs:/,$d'
echo "PASS two independent routes and $n rejected writeback inventories"
