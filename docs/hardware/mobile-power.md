# Mobile power and idle policy

On Xiaomi Pad 7 and POCO Pad X1 the kernel can use confirmed panel, input,
accessory and media events to coordinate background work. This interface
requires a kernel built with `CONFIG_QCOM_UKE_MOBILE=y`. The commands below
use the Uke Control 3.131.0 interface. Availability in a signed release and
physical power measurements are pending.

## Inspect the running system

```sh
cat /sys/kernel/uke_mobile/policy
uke-control mobile status
uke-control mobile watch
```

Watch waits for kernel notifications. Stop it with Ctrl+C. A missing policy
file means this interface is unavailable. Unknown panel state prevents idle
classification. Closing the cover alone cannot switch off the panel.

| Event | Automatic behavior |
| --- | --- |
| Touch, pen or keyboard input | Exit quiet work settings and temporarily reduce background huge page scans. |
| Reading or idle charging | Eligible memory latency and Wi-Fi workers back off after repeated idle samples. The performance profile keeps their normal cadence. |
| Running PCM, camera, video or external display | Protect the stream against idle classification. |
| Confirmed blank panel with no protected stream | Enter light idle after 15 seconds, or 5 seconds with a closed cover. Enter deep idle after 120 seconds. |
| Deep quiet interval | Defer periodic compaction checks and limit speculative swap reads on cold random faults. Preserve direct allocation requests. |
| Successful natural wake after a long idle | Allow eight seconds of maintenance. The first opportunity is after 15 minutes. Later intervals grow to 30 and 60 minutes. The kernel arms no wake alarm. |
| Aborted or subsecond sleep | Expose retry advice up to 64 seconds. User input, real alarms and wake IRQs remain available. |

For sensors, a consumer may request `auto` through `ssc_batch_period_us`
before starting an eligible buffered gyroscope stream. The kernel checks
timestamps, FIFO capacity, buffer space, watermark and advertised rates.
The effective period can be zero even when the request succeeds.

## Select a job or a desktop session

```sh
uke-control mobile app "$$"
uke-control mobile run managed -- /usr/bin/sleep 180
uke-control mobile measure 300
```

Only opt in work that can tolerate pauses. Avoid communication clients,
active file transfers and tools holding shared locks. A managed scope can
lower CPU and I/O weights in light idle. In deep idle the user manager can
pause the scope for up to five minutes of running time. It can thaw it
earlier on a policy change. A separate service owns the automatic thaw.
Under memory pressure the controller can request up to 8 MiB of cold file
cache reclaim from that scope when I/O and refault checks permit.

Run `uke-control mobile standby` in a local graphical session only when
automatic standby is wanted. It follows the panel cycle and asks logind
once during deep idle if the session is locked and idle. Existing sleep and
idle inhibitors remain in force. Stop it with Ctrl+C. Check supported
gesture, cover and accessory permissions with `uke-control wake status`.

## Read the counters and revert decisions

```sh
sudo cat /sys/kernel/uke_mobile/statistics
```

Mode durations include suspended time. Never add them to `sleep_ns`.
The `dark_sleep_ns` value covers sleeps attributed to a blank panel on
resume. Hardware residency needs independent SoC counters. Process DMA
references can share memory and the UID I/O totals include other processes
belonging to the same account. Unavailable telemetry is not a zero reading.

An administrator can write `0` to `/sys/kernel/uke_mobile/enabled` to
disable adaptive decisions and `1` to enable them again. Lifecycle
accounting continues. Already scheduled work and active sensor streams
can retain their settings until their next decision or restart.
