# Uke Linux 7.4 driver checks

Run host checks on the PC. Keep the development output separate from
installable releases.

* `check-iris-serial.sh TREE` exercises capture readiness, busy thresholds,
  multiple sessions, clock restoration and CPU latency expiry with host stubs.
  Run with `CC=gcc` and `CC=clang`.

* `check-power-profiles.sh TREE` checks launch placement, CPU limits, memory votes,
  station idle intervals, GPU and UFS scaling, bandwidth and QoS rollback with GCC and Clang.
  Keep the profile changes paired with the matching touch fixture.
* `check-link-rates.sh TREE` replays Uke DWC3 probe and resume, UFS PHY
  selection, host and peer negotiation, and the DP pin assignments under
  UBSan. Run with `CC=gcc` and `CC=clang`. The checks require no device.
* `check-touch-irq.sh TREE` also covers the applied game profile, bounded
  frame requests and the delivered matrix rate. A complete window needs
  129 distinct matrices during a continuous touch.
* `check-drivers.sh TREE SOURCES` unpacks the pinned test inputs into a
  temporary directory. It exercises DP, QMP, Type-C, CAMSS, Iris and QDSP6 functions
  from the final kernel tree with host fixtures for their hardware interfaces.
* `check-host.sh TREE SOURCES` takes the patched tree and existing RPM sources.
  It checks driver digests, extracts the current functions and runs host tests.
  Q6V5 PAS, SoundWire, UCSI, GENI, CCI and DP LPCM checks use
  host stubs for external calls. Other groups use the pinned
  lifecycle fixtures in a temporary directory. Select a native compiler
  with `CC`. The compiler must support the undefined behavior sanitizer.
* `check-vm.sh DEVELOPMENT_OUTPUT` requires the cross-toolchain on PATH,
  SENEMOS_ARM64_ROOT, SENEMOS_VM_ROOT and SENEMOS_VM_FEDORA_DTB from the
  PC build environment. It boots a local image in an isolated ARM64 VM and
  loads selected modules and their dependencies. It checks module loading
  only.
* `check-vm.sh DEVELOPMENT_OUTPUT --usb-profiles` selects MTP, PTP and ADB
  on fresh FunctionFS mounts, verifies ACM, checks invalid profile and
  access errors and repeats selection across last close without a cable.
* `check-device.sh RELEASE BOOT TEST` is a manual, single-boot lab check.
  Run from standard input as root on a previously identified, accepted tablet.
  Supply its exact running release and the first twelve hex digits of the
  SHA-256 of /proc/sys/kernel/random/boot_id including the newline. Check
  available resources and concurrent activity first. Never include this
  script in a kernel package or boot image.
  * `media` uses idle Iris nodes and the Adreno Vulkan driver to pass
    alternating synthetic frames through five pipelines. It checks both
    luminance and frame order, without reading a camera.
  * `interop` requires H.264 Iris decode into DMA-BUF and checks 24 EGL
    imports by the FD732 driver along with the downloaded frame order.
    It depends on the GStreamer GL upload diagnostics.
  * `ssc` observes an already active accelerometer stream.
  * `display` expects the two active test modes, host role and an authorized
    USB hub with a child. Run before and after physical attachment. Inspect
    the monitor, child device operation and audio separately.

No automatic submissions, installation, cable manipulation, camera capture,
power transitions or changes to device policy are part of these checks.

## Application devices on Uke 7.4

Run `tools/build/prepare-uke-appnodes.sh TREE SEED NEW_CONFIG` in the ARM64
build environment to merge the application fragment into an existing 7.4
seed. Use the Linux source with v4l2loopback included. Run
`check-appnodes.sh CONFIG` on the resolved configuration and
`check-pack-maker.sh TREE` on the matching battery driver.

`check-vm.sh DEVELOPMENT_OUTPUT --appnodes` extends the isolated guest with
a virtual xHCI controller, serial adapter and read-only optical media.
It checks module aliases, device lifetime, frame transfer, NT semaphores,
memory sharing, PPP creation and opening the ublk control device. The
guest has no network or physical USB passthrough.

`check-device.sh RELEASE BOOT appnodes` uses the same lab prerequisites
as the other device checks. It inspects installed module metadata, IIO
labels, public system identity and cache fields. It requests a single
privileged read of the existing OEM vendor group to compare the battery
pack name with the standard manufacturer property. Unsupported firmware
or an unrecognized reply leaves the check incomplete. Do not run this
diagnostic while another test owns the device.

### Consumer interfaces

* NT synchronization, UDMABUF, generic PPP and ublk control are built in.
  USB serial, mobile broadband, printer, optical and MIDI drivers use
  hardware matching. The SCSI generic interface follows the SCSI device.
* For a virtual camera, an administrator can load
  `modprobe v4l2loopback exclusive_caps=1`. Start the producer before
  listing capture devices. VKMS and usbmon are also explicit-load modules.
  Discover the device by subsystem and capabilities. Numeric indices vary.
* The accelerator class supports compatible QAIC PCIe cards. The onboard
  Hexagon path uses FastRPC. Gunyah requires a registered resource manager.
  Retain distro device permissions and application sandbox policy.

## General Fedora support

The cumulative 7.4 configuration producer `tools/build/prepare-uke-appnodes.sh`
also applies `uke-general.config`. Landlock starts in the default LSM list.
Applications opt into restrictions. Keep SELinux enabled. The kernel SMB
client accepts SMB 2.1 and later. No share is mounted at boot. ISO 9660,
UDF, Wacom, CAKE, IPVLAN, VXLAN and the MIDI 2.0 gadget function use modules.
MPTCP is available to requesting sockets. The default traffic scheduler,
routing and USB composition are unchanged.

Use `check-general.sh FINAL_CONFIG` after olddefconfig. Run the existing
`check-vm.sh DEVELOPMENT_OUTPUT --general` for a separate ARM64 guest.
The PC needs mkudffs and genisoimage, or set `UKE_ISO_FIXTURE` to an
absolute path to a small ISO with a root file test.txt containing UKE.
The guest has no external network or real USB device. Test an authorized
SMB share, a supported Wacom peripheral, simultaneous MPTCP paths and
MIDI events with a physical host separately.

Run `check-idle-timers.sh`, `check-wifi-idle.sh` and `check-wifi-suspend.sh`
with the Linux source path. The Uke Adreno and UFS devfreq monitors use
deferrable sampling with the same nominal intervals. The standard timer
attribute exposes the mode. The WCN6750 status timer uses the longer
interval only for a single associated power-saving station after empty
polls. The ath11k `uke_mon_backoff` switch restores the baseline at zero.
Retain existing firmware, OPPs, wake sources and thermal limits. Compare
suspend success, frame pacing, storage latency and Wi-Fi burst losses
against the matched baseline before promotion.

## Touch interrupts

Run `check-touch-irq.sh TREE` on the host to exercise the IRQ handler and
THP decoder against synthetic SPI completions. The `--general` guest checks
the signed touchscreen module and its parameter. On an approved tablet
boot, `check-device.sh RELEASE BOOT touch-irq` samples ten seconds without
changing settings. Keep the screen on at a fixed refresh rate. Compare
matched windows with `nt36532_uke_touch.reuse_scan_page` disabled and enabled.
The default is enabled. Setting the parameter to zero restores explicit
addressing. DMA counts cover all GPI channels.
With reuse enabled, both messages per accepted scan and GPI interrupts per
touch IRQ must be below 1.5, halfway between one and two transfers.
In input_stats, page_reuses counts completed
direct reads and page_blocked reports fallback until firmware reinitialization.
Verify first contact, drags, releases, pen input, panel cycling, suspend
and gesture wake on hardware before promotion.
