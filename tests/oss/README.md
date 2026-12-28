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

To check the battery work queue and LED consumers, set `linux` to the
prepared 7.4.x kernel source directory and run these checks on the host.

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

## External module headers

Run `bash tests/oss/test-active-devel.sh PARENT_SPEC` with the cumulative
spec after the OSS runtime layer. Use
`packaging/rpm/kernel/include-active-devel.sh PARENT_SPEC SOURCES NEW_SPEC`
with an empty destination for Source614. The resulting spec exports
the development tree while the kernel patches are active. Its RPM check
verifies eight affected headers and compiles an ARM64 external module
with those interfaces.

## Uke link rates and media

On the approved tablet, run `bash tests/usb/uke-rates-live.sh "$expected"`
as root for a snapshot of negotiated links and cached limits. The Gen 2
request is off by default. Only a qualified boot with `dwc3.uke_gen2=1`
requests the faster mode. A SuperSpeed Plus ceiling alone does not confirm
the negotiated rate. Record direct USB peers separately from DP docks.
Compare UFS maxima with the current power state and gear.

For an idle Iris encoder, use a regular user session and run
`bash tests/media/iris-uhd-rate-live.sh "$expected" short` for two
240-frame 3840×2160 NV12 trials. The script verifies the registered
encoder and both V4L2 queues, then reports elapsed time, encoded frame
count and latency. The default full run adds HEVC at 64 fps. Input is
synthetic. Report camera capture and output decoding separately.

## Wi-Fi Aware discovery

The foreground NAN client takes `IFACE publish|subscribe NAME [PUBLIC-TAG]`.
Run `--self-test` offline first. The publisher sends an optional public
tag as service-specific information. The subscriber filters received
matches locally. Names and tags use up to 255 ASCII letters, digits,
underscores, dots or hyphens. Never transmit credentials or private
identifiers. Tags do not authenticate peers. Discovery requires an
idle supported interface and a second peer. An active management
connection must remain available independently. A match does not open a
data path. Check the stop indication before repeating the test.
