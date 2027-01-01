# Iris clock for decode-limited serial clients (Linux 7.4.0)

Date: 1 January 2027.

## Problem

Chrome's VA-API path waits for each picture before it submits the next input, so the decoder never has a queue.
`iris_scale_clocks()` derives the clock from the inputs queued in the last second, with a floor of 60 fps (`max_mbps / max_mbpf`).
When playback is limited by decode time, the measured rate follows the clock, and a low clock keeps itself low.
At 2560x1440 the decoder stays mostly at 576 MHz and about 100 frames/s, although 1098 MHz is available.
`iris_serial_decoder_rate()` already adds headroom for this case, but only from 3840x2160.

## Change

`patches/01-*.patch` measures the share of time in which a single queued input is being decoded, over 100 ms windows.
Above 75% the session requests the highest OPP, until the share falls below 38%.
The request is applied once for all sessions and expires after 300 ms without new inputs.
Sessions with a deeper queue, encoders, other platforms and the UHD rule are unchanged.

`patches/02-*.patch` limits the CPU wake-up latency to 100 us while that share is high.
A serial client sleeps and wakes at least twice per picture, and the deep idle states take 1150 to 1850 us to leave. WFI stays allowed.
Every input renews the limit, and it is dropped 300 ms after the last one.

## Results

The first tables were measured with patch 01 only.

Source: the input files match the cumulative patch for Linux 7.4. Linux 7.4.0-73 differs only in `iris_vdec.c`; the patch applies there with offsets.

Build: `qcom-iris.ko` compiles for 7.4.0-20 and 7.4.0-73 with clang 23.1.8. A complete kernel package was not built.

Tablet: Xiaomi Pad 7, Fedora Rawhide KDE, Chrome 159, balanced profile, 144 Hz panel.
The 7.4.0-20 image was booted from RAM with a local module certificate, and only `qcom-iris.ko` was exchanged. 7.4.0-73 was not booted.

Local 60 fps clips at 3x speed (180 frames/s needed), one 5 s run each:

| Clip | Before: frames/s, stalls | After: frames/s, stalls |
|---|---|---|
| VP9 1920x1080 | 143, 20 | 180, 0 |
| VP9 2560x1440 | 97, 30 | 157, 14 |
| H.264 2560x1440 | 55, 25 | 98, 30 |
| HEVC 2560x1440 | 91, 31 | 161, 13 |
| VP9 3840x2160 | 106, 30 | 108, 29 |

YouTube VP9 60 fps at 3x, 6 s per run (18 s of video needed):

| Stream | Before | After |
|---|---|---|
| 1080p | 795 frames, 15.2 s played, 2 stalls | 1079 frames, 18.0 s played, 0 stalls |
| 1440p | 521 to 537 frames, 9.0 to 11.4 s played, 1 to 2 stalls (3 runs) | 741 frames, 10.4 and 12.3 s played, 2 stalls (2 runs) |

Clock during steady playback of the VP9 clips:

| Playback | Before | After |
|---|---|---|
| 1440p at 1x | 576 MHz | 576 MHz |
| 1440p at 1.5x | 576 MHz | alternates between 576 and 1098 MHz, no dropped frames |
| 1080p at 2x | not measured | 576 MHz |
| 1440p at 2x | not measured | 1098 MHz, no dropped frames |

Decoded VP9 pictures at 1080p, 1440p and 2160p have the same MD5 before and after. No Iris kernel message appeared.

Both patches, power-saver profile, VP9 1920x1080 at 60 fps in Chrome. A direct capture path for the VA driver is proposed separately in uke-linux-hardware-support:

| Driver | Frames/s at 4x, clip |
|---|---|
| packaged VA driver, patch 01 | 178 |
| direct capture, patch 01 | 203 |
| direct capture, patches 01 and 02 | 217 to 219 (3 runs) |

The latency limit was 100 us during decode-limited playback and absent at 1x and 2x and after playback ended.

Interactive YouTube playback at 1080p and 3.5x in the power-saver profile, with both patches and the direct capture path, also ran without stalls.

## Limits

- 1440p at 3x still stalls. Chrome decodes one picture at a time, and pauses when any decoder falls behind.
- At 1440p and 1.5x the decode load is close to both thresholds, so the clock changes a few times per second.
- Patch 02 costs power while it is active. This was not measured.
- Power consumption, timed long playback, 10-bit video, suspend and POCO Pad X1 were not tested.
- Time spent waiting for a free CAPTURE buffer counts as decode time.
- With or without this patch, a paused decoder can keep its last clock request while another session runs. This layer does not change that.
