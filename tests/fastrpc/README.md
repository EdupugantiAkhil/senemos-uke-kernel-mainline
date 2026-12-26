# CDSP transfer check on POCO Pad X1

Use a development PC with Clang and LLD supporting Hexagon v73 and
AArch64, the Fedora FastRPC headers and ARM64 libcdsprpc, a matching
ARM64 sysroot and the Uke Linux 7.4 tree containing INVOKE_ASYNC.
Build outside the kernel output and any installed runtime.

```sh
./build.sh "$linux" "$fastrpc_usr" "$arm64_sysroot" "$output"
```

The client uses the installed non-secure user session. The separate
DSP module exports one FastRPC v1 entry point for a fixed 4 KiB byte
transform. The host oracle checks the arithmetic and rejected arguments.
The ARM64 program has no CPU implementation of the DSP function.

Use only on an accepted, idle device with working CDSP firmware, an
active local user, a free CDSP test window and the installed uke-htp
launcher. Keep both checked test binaries and SHA256SUMS in a private
temporary directory for the duration of the run. Run from that directory
as the active user. Never run as root. Choose sync for the baseline
or async on a kernel with the documented Uke SYNX ioctls.

```sh
sha256sum --strict -c SHA256SUMS
ADSP_LIBRARY_PATH="$PWD" timeout -k 2 26 /usr/bin/uke-htp -- \
    /usr/bin/env -C /run/uke-htp/cdsp "$PWD/synx-transfer" async
```

The first job processes a random page. The second consumes that output,
using its completion fd as an input dependency in async mode. Both jobs
use separate output pages. Check for two successful individual fences
in async mode, byte-for-byte agreement, unchanged input and a zero exit
status. Check the session, remote processor, DMA and error counters before
and after the test. Do not reuse the pages or repeat a timed-out request.
Remove temporary files afterwards. This check needs no new RPM.

An independent hardware-information control uses the existing GGML
[b13548 HTP interface](https://github.com/ggml-org/llama.cpp/blob/b13548/ggml/src/ggml-hexagon/htp/htp_iface.idl).
Use only the matching v73 binary on this target. No model is needed.
Run from the private client directory after checking its manifest.

```sh
lib="$HOME/npu-runtime/llama-b13548/lib"
test "$(sha256sum < "$lib/libggml-htp-v73.so" | cut -d' ' -f1)" = \
  9e2459dc41a3c4aeffd9cee31226e97189ecb61d7217e8d1fb1294eae01df69c || exit 1
ADSP_LIBRARY_PATH="$lib" timeout -k 2 26 /usr/bin/uke-htp -- \
    /usr/bin/env -C /run/uke-htp/cdsp "$PWD/synx-transfer" hwinfo
```

The control compares four fields from a synchronous 24-byte reply
and an asynchronous DMA-BUF reply. It ignores structure padding. This
is independent of the two-pass integrity check.

When the kernel exposes `/sys/firmware/uke/fastrpc/listener_shutdowns`,
compare it alongside `rpc_errors`, `rpc_interruptions` and `last_error`
from a separate privileged observer. Keep the client unprivileged.
For an isolated successful run, expect no new errors or interruptions,
an unchanged last error, and zero calls in flight after process exit.
A pending listener may return DSP AEE_EBADSTATE during successful process
exit. Count one shutdown for that pair and none when no listener was
waiting. A shutdown alone does not establish transfer success.
