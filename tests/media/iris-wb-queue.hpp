// SPDX-License-Identifier: GPL-2.0-only
// Single event-loop owner. Keep one standalone WB2 commit pending while
// Iris consumes previous frames. Device setup and STREAMOFF are external.
#pragma once
#include "iris-wb-slot.hpp"
#include <array>
#include <optional>

namespace uke {
template<unsigned N, class Io = DeviceIo> class IrisWbQueue {
    static_assert(N >= 2 && N <= VIDEO_MAX_FRAME);
    std::array<std::optional<IrisWbSlot<Io>>, N> slots;
    enum class State { Empty, Running, Failed };
    State state = State::Empty;
    unsigned next = 0, writing = N;
    uint64_t last = 0;

public:
    // Supply dedicated file descriptions and N allocated Iris OUTPUT slots.
    // An unsuccessful preparation may still own imports. Always retire.
    bool prepare(int drm, int iris, uint32_t w, uint32_t h) {
        if (state != State::Empty)
            return false;
        state = State::Failed;
        for (unsigned i = 0; i < N; i++) {
            slots[i].emplace(drm, iris, i);
            if (!slots[i]->prepare(w,h))
                return false;
        }
        state = State::Running;
        return true;
    }

    bool failed() const { return state == State::Failed; }

    // A zero FB with a healthy queue means backpressure. Wait for the
    // existing fence or a dequeue event. No spin and no CPU copy.
    uint32_t begin(uint64_t ptsUs) {
        if (state != State::Running || writing != N)
            return 0;
        if (!ptsUs || ptsUs <= last) {
            abort();
            return 0;
        }
        for (unsigned j = 0; j < N; j++) {
            unsigned i = (next + j) % N;
            if (uint32_t fb = slots[i]->begin()) {
                last = ptsUs;
                writing = i;
                next = (i + 1) % N;
                return fb;
            }
        }
        return 0;
    }

    // Abort immediately on a failed atomic commit or a missing out-fence.
    void abort() { state = State::Failed; }

    // Supply the matching borrowed out-fence after its readiness event.
    bool encode(int fence, uint64_t ptsUs) {
        if (state != State::Running || writing == N || ptsUs != last ||
            !slots[writing]->encode(fence, ptsUs)) {
            abort();
            return false;
        }
        writing = N;
        return true;
    }

    // Only the matching raw OUTPUT dequeue releases a slot. Compressed
    // CAPTURE order need not match the sequence of submitted raw buffers.
    bool release(const v4l2_buffer &done) {
        if (state != State::Running || done.index >= N ||
            !slots[done.index]->release(done)) {
            abort();
            return false;
        }
        return true;
    }

    // Cleanup can be retried. A failure on one framebuffer must not
    // suppress cleanup of the other independent allocations.
    bool retire(bool detached, bool stopped) {
        abort();
        if (!detached || !stopped)
            return false;
        bool ok = true;
        for (auto &slot : slots) {
            if (!slot)
                continue;
            if (slot->retire(true,true))
                slot.reset();
            else
                ok = false;
        }
        if (!ok)
            return false;
        writing = N;
        next = 0;
        last = 0;
        state = State::Empty;
        return true;
    }
};
} // namespace uke
