# Paired FS19xx feedback statistics

Run `bash <path-to-this-directory>/check.sh` from the Linux source root.
Set `VI_ARM64=1` with the existing Senemos host environment to run the
C/Rust replay under AArch64 QEMU. The review tool always runs on the PC.
Use `check-observe.sh` to exercise the stream checks against synthetic state.

## Diagnostic interface

With Rust and the VI diagnostic option enabled, the privileged, read-only
`q6apm_uke/vi_moments` file in debugfs shares the existing single capture
per protected playback graph. Read only one of the three VI files per
stream. A successful read contains 240 frames at 48 kHz, a versioned
header and four rows in lane order. L and H denote signed low and high
halfwords. Each row contains the two sums, two sums of squares, sum of
pairwise products, two sums of magnitudes, counts of samples at either
S16 endpoint and two activity masks. Mask bit n means at least one sample
changed within the corresponding 48-frame block.

After separate signed deployment and device checks, `observe-223.sh`
takes the expected Dev release and owner PID of an already approved
four-channel aplay stream. It issues diagnostic queries and one capture.
It neither starts playback nor changes gain. Keep reports private.
Discard the run if the stream, protection state or device changes.

On the PC, build `rustc --edition 2021 -O review.rs -o review` and run
`./review BASELINE REPORT` on two saved reports from matching stimuli,
routing and gain. The output includes AC RMS counts, correlations, RMS
changes in dB and percentage changes of the low-to-high ratios for AC RMS
and mean magnitude. These ratios depend on signal content, offsets and
noise. No physical units or gain permission follow from this comparison.
