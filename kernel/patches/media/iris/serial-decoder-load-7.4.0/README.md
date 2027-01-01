# Iris serial decoder load on SM7675

The [Linux 7.4 cumulative patch](../../../cumulative/linux-7.4/sm7675-uke.patch)
includes this series. Apply it only once. The standalone layer targets the
earlier cumulative tree identified by `preimages.sha256`.

A client that submits one input per decoded picture can become limited by the
decoder clock. The driver samples time with an available capture buffer in
100 ms windows. Above 75% load it requests the highest available decoder OPP
and a CPU wake-up latency of 100 µs. Two consecutive windows below 38% end
the request. Each session expires 300 ms after its last qualifying input.

The policy applies to streaming SM7675 decoders below UHD. Encoders,
deeper queues and the separate UHD operating-rate policy keep their usual
clock calculation. The CPU latency request is shared across sessions and
can increase power consumption while active.

Run [the host test](../../../validation/linux-7.4/check-iris-serial.sh)
with the patched Linux source directory as its argument. On the earlier tree,
run the following from the repository root to test and restore the sources.

```sh
layer="$PWD/kernel/patches/media/iris/serial-decoder-load-7.4.0"
"$layer/build-with-layer.sh" "$TREE" "$layer" \
    "$PWD/kernel/patches/validation/linux-7.4/check-iris-serial.sh" .
```
