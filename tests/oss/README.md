# Uke kernel inventory and measurements

Run the host checks from the checkout root. With the matching Linux worktree
in `../linux`, `make validate` also checks WCN6750 group reception. Use
`make validate-group-rx KERNEL_SRC=/path/to/linux` for a separate tree.
The test exercises the copied header and receive flags across consecutive
unicast, group and failed frames.

```bash
bash tests/oss/test-readiness.sh
bash tests/oss/test-twt.sh
make validate-group-rx
bash tests/power/test-residency.sh
bash tests/storage/test-ufs-queue.sh
bash tests/storage/test-ufs-window.sh
```

The 7.4.x power tests use the same prepared kernel sources.

```bash
bash tests/power/battery-status-publication.sh "$linux/drivers/power/supply/qcom_battmgr.c"
bash tests/power/test-power-leds.sh "$linux"
```

## Inventory

Set `expected` to the exact approved kernel release from the signed
package and select `parent` for the baseline or `candidate` for the assembly
including Sources652–655. Generate the standalone script on the build PC.

```bash
bash tests/oss/readiness.sh emit candidate "$expected" > inventory.sh
```

Review the generated file and run it with Bash as root on the approved
tablet. The checks require a healthy boot with matching active and next
slots, no pending switch and no concurrent package transaction. They
inspect kernel settings and currently bound devices. The candidate
profile additionally checks module metadata, the registered Xiaomi HID
driver and the ownership and mode of the battery snapshots. It does not
load modules, query battery firmware or require a paired stylus. Keep
cryptographic package and module verification in the delivery path.

## Sleep and storage

Run `bash uke-residency.sh capture` on the tablet twice, once on each side
of an ordinary transition. Save both outputs privately. Compare them
on the PC with `bash tests/power/uke-residency.sh compare suspend before after`.
For two snapshots with no required sleep transition use `interval`.
Compare only values within one boot. Per-CPU times are in microseconds.
Firmware ticks have no implied conversion to wall time. Missing evidence
remains unavailable. An unchanged counter cannot identify a wake source.

The storage test needs a quiet device window and sufficient free space.
Place `ufs-mcq.sh`, `ufs-window.inc` and `ufs-queue-check.awk` together and run
`bash ufs-mcq.sh` as root. The test preallocates a temporary 32 MiB regular
file, checks for one stable extent, filters a private trace to its read
range, and verifies complete block coverage and controller errors. It
removes its file and tracing instance on exit. Preserve the results
privately. Schedule physical transitions and sustained load separately.

For the extended read workload and runtime power counters see the
[storage checks](../storage/README.md).

## Wi-Fi firmware counters

With an approved candidate, run `bash twt.sh capture "$iface" "$expected"`
on Uke as root before and after normal use. Save each output privately.
The script queries the existing interface with ethtool. It does not scan,
join a network, request a TWT session or record peer addresses. Compare
on the PC with `bash tests/oss/twt.sh compare before after`.

The `twt_fw_*` fields are device-wide counts since driver initialization,
shared by interfaces. Compare only one device and boot. Each firmware
operation records status zero in `_ok` and nonzero in `_other`. A nonzero
code can include already enabled or peer teardown. An enable response
does not prove a negotiated dialog. An add response does not establish
that the dialog remains active or that it saves power. Check for an
increase in malformed records before interpreting the deltas.

## Camera callbacks

After applying the runtime layer to the matching production source tree,
run `bash tests/oss/test-flicker-ffi.sh "$tree"` on the PC. The host C test
calls the Rust entry points through the native camera header. It uses
synthetic calibration and callback responses only.

## Development RPMs

Run `bash tests/oss/test-local-dnf.sh "$latest" "$fingerprint_file"`
as a regular x86-64 user with DNF5 and user namespaces available. Use
the builder's saved signing fingerprint independently of the RPM pair.
The test verifies key trust, dependency handling and a complete offline
installation under a disposable root. It compares installed bytes with
the development output. It never boots the image or changes system trust.

## CDSP capabilities

On a PC with Clang, run `bash tests/oss/test-cdsp-abi.sh "$tree"` with
an ARM64 Linux source tree. The test checks the request number and the
layout of the capability query used by `ukectl firmware cdsp-probe`. It
does not execute donor scripts or contact a device. Older drivers can
interpret the first word as a domain selector even when the layout matches.
This test cannot establish DSP availability or compute accuracy.

## EVA replies

After applying the EVA runtime layer, run
`bash tests/oss/test-eva-hfi.sh "$tree"` on the PC with GCC and the address
and undefined behavior sanitizers. The test presents synthetic session events,
acknowledgements and DME completions to the production header. It checks
wrapped messages, incomplete writes and stale transaction IDs. An unrelated
event is ignored by this parser. No firmware is loaded and a successful test
does not establish a working EVA session or motion estimation accuracy.

With the local CVP commands applied, run
`bash tools/build/pc-eva-local.sh "$tree"` with GCC and Clang. It compiles
the driver DMA paths against a host fixture and checks pool bounds, alias
rejection, translation failures and release ordering. The PC camera firmware
check also exercises the peer and acknowledgement gates.

Use `bash tools/build/pc-eva-stop.sh "$tree"` on a prepared EVA tree
to exercise shutdown and retries with injected late reads. Run
`bash tests/media/test-eva-retirement.sh` to check the offline trace
reader. It uses synthetic data and requires GNU awk.

For a tree with CVP session flush and power preparation, run
`bash tools/build/pc-eva-drain.sh "$tree"`. GCC and Clang exercise
the session commands and readiness checks with simulated replies
and registers. Also run the PC camera firmware test to check that a
failed session or power stop invalidates the frame results.

For a private, single-task capture, run
`gawk -v mode=pair -f tests/media/eva-retirement.awk "$capture"`.
The other modes are `init`, `session` and `video`. Use one time-ordered
function and event trace between `start-trace` and `end-trace` lines.
Keep the `scope pid=N` prefix and the `loss-counters N 0`, `trace cleaned`
and `faults 0` records from the independent postchecks. See the fixture
for the eight functions and the redacted DMA and unmap formats. Do not
enable `io_page_fault`. The reader verifies the order of reported events.
Motion, delayed faults and power require separate checks.

Build `tests/media/eva-pair-motion.rs` on the PC with `rustc --edition=2021`.
Provide the paired 640x480 status records on standard input. Use the
default for the translated test pattern and `--park-joy` only for the
verified natural pair. An out-of-tolerance result reports the worst
point and the number within two pixels on both axes for one consistent
direction. Every reference point must pass. A malformed or failed
request has no usable measurement.

For a kernel with the flush handshake, add `-v drain=1` and include
`uke_eva_vpu5_open_session`, `uke_eva_vpu5_start_dme`,
`uke_eva_vpu5_submit_dme`, `uke_eva_vpu5_stop_dme`,
`uke_eva_vpu5_close_session`, `eva_vpu5_session_exchange`,
`eva_vpu5_idle_state` and `uke_eva_pas_suspend` in the same filter.
Verify these symbols are traceable on the pinned build first. Function
entry shows call order only. Check the write result and post-run status
separately to establish that the calls succeeded.

For kernels that delegate MVS1 power control, include the built-in
`dev_pm_genpd_set_hwmode` function for the issuing task and use both
`-v drain=1` and `-v handoff=1`. The reader expects one transition after
queue publication and another during the DMA idle check. Verify the
controller and execution domains are both off after each successful stop.

For one packed NV12 motion request, include `sm7675_eva_motion_ioctl`
in the same task filter. Supply the input geometry explicitly, for example
`gawk -v mode=motion -v geometry=1920x1080 -v drain=1 -v handoff=1 -f tests/media/eva-retirement.awk "$capture"`.
The reader checks the private padded images and both persistent buffers
for 640x480, 1280x720, 1920x1080 and 3840x2160. Use a separate trace
per request. Shared DMA-BUF input has a different lifetime.

## EVA optical flow sizing

Build `tests/media/eva-of-layout.rs` with `rustc --edition=2021` on the
PC. Pass the image width and height as decimal arguments. The result
separates the per-resolution OFExt persist2 requirement from the larger
session reservation. Add `--nv12` for the 13 requirements of the linear
NV12 half-scale profile without optional buffer 44. The IDs describe
memory requirements only. They do not identify firmware descriptor
positions or total memory usage. The command accepts widths
128 through 1920 in steps of four and heights 128 through 1440 in steps
of eight. It issues no hardware commands. Use `rustc --edition=2021 --test`
on the same source to check layout, bounds and alignment.

Use `--frame` to list byte offsets, roles and declared lengths for a
single-pass NV12 frame at half scale with confidence and SLIC enabled.
This profile omits GME and the external motion map. Pass `--check-frame`
instead to inspect exactly one 636-byte little-endian command on standard
input before buffer mapping. It checks the command type and length, the
13 descriptor sizes, zero offsets and nonnegative active handles. Keep
captures private. Geometry comes from the command line. The check covers
declarations only. Verify session configuration, actual allocations,
output values and hardware completion separately.

## EVA application input

For a prepared tree with `linux/uke-eva.h`, run
`bash tools/build/pc-eva-motion.sh "$tree"` on the PC. It checks the request
and copy paths with a simulated device, then exercises the example client
with a wrapped ioctl. Build `tests/media/eva-motion.cpp` with C++17 against
the matching exported UAPI headers. The client takes width and height and
reads exactly two linear NV12 frames from standard input, reference first.
Use packed rows with no padding at 640×480, 1280×720, 1920×1080 or 3840×2160.

The privileged `/dev/uke-eva` interface returns a single global motion
matrix in the reported transform domain. Each request includes session
startup and shutdown. Use `eva-motion 640 480 --pixels < pair.nv12` to
express that transform in input pixel coordinates. The client preserves
the direction supplied by firmware. For a point (x, y), multiply the
row-major matrix by (x, y, 1) and divide the first two components by the
third. Discard the entire output on error. Hardware accuracy,
reopening, throughput and power require separate device tests.

### Estimate a dominant translation

For a mostly translating scene, use
`eva-motion 640 480 --translation < pair.nv12`. This optional packed-input
mode requires a successful EVA result. It reports integer pixel offsets
from the current frame to the reference and the number of supporting
matches. The original raw and `--pixels` outputs remain unchanged.

The client searches up to six pixels around each hardware prediction
on an 8×6 grid. It discards matches at the search boundary, ambiguous
textures and high residuals. At least 12 matches and two-thirds agreement
within one pixel are required. A separate 7×5 grid checks that the proposed
shift does not increase the sampled luma error relative to either the
rounded hardware prediction or stationary frames. A rejected fit exits
with status 1 and no output. This mode spends additional CPU time on luma
samples. It cannot estimate dense flow, retain perspective or accept
DMA-BUF input.

### Estimate local movement

Use `eva-motion 640 480 --sparse-flow < pair.nv12` with packed input.
The header gives the frame dimensions and point count. Each subsequent
line has four integers `x y dx dy`. The current pixel (x, y) matches
the reference pixel (x + dx, y + dy). The CPU refines up to 48 hardware
predictions and searches in reverse to check each match within one
pixel. Omitted points have no reliable estimate. The client returns
an error if all points are omitted. This mode does not issue OFExt
commands or provide per-pixel optical flow.

### Identify the raw matrix convention

Build `tests/media/eva-shear.rs` on the PC with `rustc --edition=2021`.
Run `./eva-shear --pair > pair.nv12` to generate two 640×480 frames.
The horizontal shift varies by row, from −4 pixels at row 48 to +8 at
row 432. For a capture of this exact pair from a compatible client,
feed the single raw `domain=` line to `./eva-shear --check`. Omit
`--pixels` on the client to preserve the original coordinate system.

The check requires a unique mapping within two pixels on each axis at
all 15 points. The output `center_offset` multiplies the half-width and
half-height added before scaling to the reported domain. A direction of
`1` maps the first image to the second and `-1` maps the second to the
first. The PC tool never opens a device. Synthetic matrices can test
the reader but cannot establish the hardware convention or accuracy.

### Direct DMA-BUF input

With the matching DMA-BUF ioctl and headers, a producer can pass two
completed, separately exported images to the client as inherited file
descriptors, for example `eva-motion 3840 2160 --dmabuf 3 4 --pixels`.
Each file must refer to a static, readable linear NV12 DMA-BUF starting
at byte zero. Use stride equal to width, luma rows rounded up to 32,
then chroma rows rounded up to 16. At 3840×2160 this takes 12,533,760
bytes per image. The driver checks the mapped extent and uses the
device's own DMA addresses.

This is a synchronous, explicit handoff. Dequeue both frames, check
producer completion and finish all CPU writes first. Hold both buffers
out of all writer queues for the entire request. No implicit release
fence is installed. On `EAGAIN`, reacquire ownership before submitting
again. On `EOWNERDEAD` (client exit 3) or loss of the client before
confirmed completion, quarantine both buffers until device recovery.
Applications using the ioctl directly must enforce the same lifetime.

## Standalone WB2 and Iris

For a passive topology check, save the DRM debugfs state before and
after querying `modetest -a -M msm-kms -e -c -p`. Use one approved
boot and one device for all three files. Keep the snapshots private.

```bash
LC_ALL=C awk -f tests/drm/cliffs-wb-route.awk before modes after
bash tests/drm/cliffs-wb-route-contract.sh
```

The first command prints the writeback connector, spare CRTC and
primary plane IDs for the fitted SM7675 route. A missing or ambiguous
route returns an error. Never reuse these IDs across boots. This
check does not grant DRM master or authorize a capture. Recheck
ownership and the idle route immediately before use.

Build `tests/media/iris-wb-slot.cpp` and `tests/media/iris-wb-queue.cpp`
separately as C++17 programs with assertions enabled and DRM headers
on the include path. Run both on the PC. They exercise the shared NV12
buffer lifecycle with simulated ioctls. Frame timestamps in these tests
are synthetic and provide no throughput measurement.

Use `IrisWbQueue<N>` with a dedicated encoder OUTPUT queue, a standalone
writeback connector and one event loop. Negotiate the visible crop and
padded format before `prepare`. Call `begin` with increasing timestamps in
microseconds. On a zero framebuffer ID check `failed()`. A healthy queue
needs a completion event before another attempt. Abort on a rejected
atomic job or a missing fence. On success pass the signalled out-fence
and matching timestamp to `encode`. Close the borrowed fence in the
caller. Return raw OUTPUT dequeues with `release` and drain compressed
CAPTURE buffers separately. Stop on any error. Call `retire` even after
partial initialization. Only confirm detach and stream stop after both
engines have released the buffers. Keep the file descriptions and queue
allocation until cleanup succeeds.

`IrisWbCapture<N>` in `tests/media/iris-wb-capture.hpp` wraps the queue
for an isolated, full-size 1080p or UHD test. Supply a dedicated DRM
master, an idle route, properties from that same file description,
a matching progressive mode blob and prepared Iris buffers. Keep
the source XR24 buffers alive while bound. The first submission
tests the modeset before applying it. Later submissions only change
the source and writeback targets and request a new out-fence.
Wait for `pendingFence()` and call `complete()` before submitting
again. The wrapper owns that fence. Stop on a failed operation,
drain the encoder, confirm STREAMOFF and call `retire`. Keep the
descriptors and buffers on any cleanup failure. A missing fence
after a successful commit requires independent device recovery.
This interface does not clone a desktop or capture a user session.

### Compare energy at 60 frames per second

Use `tests/media/accelerator-budget.sh --video60 base trial` on the PC
with two discharge logs and corresponding `base.frames` and `trial.frames`
from the same boot. Use a common workload label for matching input,
display and output settings. Record only completed output frames between
the first and last sample midpoints, including the start and excluding
the end. Each companion file uses this format.

```text
OUTPUT <label> <boot-sha256> <1920x1080|3840x2160> 60
FRAME <sequence> <presentation-us> <completion-boottime-us>
...
DRAINED <completed-frame-count>
```

Use consecutive sequence numbers, presentation timestamps at 60 Hz and
actual completion times from CLOCK_BOOTTIME. Record DRAINED after a
successful drain. The check requires continuous output, matching formats
and full window coverage within one frame. Use the current sampler to
include CPU and GPU governors and frequency limits in Hz at the start
and end of each run. The four snapshots must match. Intermediate policy
changes are not measured. It compares joules per delivered
frame, average power and mean and peak occupied CPU/GPU frequencies.
Status 1 indicates an increase and 65 indicates unusable measurements.
Check pixels and buffer retirement separately. Omit `--video60` for a
power-only comparison without video delivery evidence.

## External module headers

Run `bash tests/oss/test-active-devel.sh PARENT_SPEC` with the cumulative
spec after the OSS runtime layer. Use
`packaging/rpm/kernel/include-active-devel.sh PARENT_SPEC SOURCES NEW_SPEC`
with an empty destination for Source614. The resulting spec exports
the development tree while the kernel patches are active. Its RPM check
verifies eight affected headers and compiles an ARM64 external module
with those interfaces.
