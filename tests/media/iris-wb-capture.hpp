// SPDX-License-Identifier: GPL-2.0-only
// Standalone WB2 test client. Caller owns a dedicated KMS master and Iris
// instance, the mode blob and XR24 source buffers. Never attach a desktop.
#pragma once
#include "iris-wb-queue.hpp"

namespace uke {
// Resolve these from the objects on this fd, never from a prior boot.
// The plane and connector share DRM's standard CRTC_ID property.
struct WbRoute {
    uint32_t crtc, plane, connector, modeBlob;
    uint32_t active, modeId, crtcId, fbId;
    uint32_t srcX, srcY, srcW, srcH, crtcX, crtcY, crtcW, crtcH;
    uint32_t wbFb, wbFence;

    bool valid() const {
        const uint32_t ids[] = {crtc, plane, connector, modeBlob, active, modeId,
            crtcId, fbId, srcX, srcY, srcW, srcH, crtcX, crtcY, crtcW, crtcH,
            wbFb, wbFence};
        for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
            if (!ids[i]) return false;
            for (unsigned j = 0; j < i; ++j)
                if (ids[i] == ids[j]) return false;
        }
        return true;
    }
};

template<unsigned N, class Io = DeviceIo> class IrisWbCapture {
    IrisWbQueue<N,Io> pool;
    WbRoute route{};
    uint32_t width = 0, height = 0;
    int drm = -1, fence = -1;
    uint64_t pts = 0;
    bool attached = false, lostFence = false, stopping = false;

    enum class Job { Test, Start, Frame, Stop };

    bool commit(Job job, uint32_t source, uint32_t destination) {
        const auto &r = route;
        const bool stop = job == Job::Stop;
        const bool test = job == Job::Test;
        const bool frame = job == Job::Frame;
        const uint32_t crtc = stop ? 0 : r.crtc;
        const uint32_t ids[] = {r.plane, r.connector, r.crtc};
        const uint32_t counts[] = {frame ? 1u : stop ? 2u : 10u,
                                    frame ? 2u : stop ? 1u : test ? 2u : 3u, 2};
        uint32_t props[15]{};
        uint64_t values[15]{};
        unsigned n = 0;
        auto add = [&](uint32_t id, uint64_t value) {
            props[n] = id;
            values[n++] = value;
        };
        add(r.fbId, source);
        if (!frame) add(r.crtcId, crtc);
        if (!frame && !stop) {
            add(r.srcX, 0); add(r.srcY, 0);
            add(r.srcW, width << 16); add(r.srcH, height << 16);
            add(r.crtcX, 0); add(r.crtcY, 0);
            add(r.crtcW, width); add(r.crtcH, height);
        }
        if (!frame) add(r.crtcId, crtc);
        int32_t result = -1;
        if (!stop) {
            add(r.wbFb, destination);
            if (!test) add(r.wbFence, reinterpret_cast<uintptr_t>(&result));
        }
        if (!frame) {
            add(r.active, stop ? 0 : 1);
            add(r.modeId, stop ? 0 : r.modeBlob);
        }
        drm_mode_atomic request{};
        request.count_objs = frame ? 2 : 3;
        request.objs_ptr = reinterpret_cast<uintptr_t>(ids);
        request.count_props_ptr = reinterpret_cast<uintptr_t>(counts);
        request.props_ptr = reinterpret_cast<uintptr_t>(props);
        request.prop_values_ptr = reinterpret_cast<uintptr_t>(values);
        request.flags = frame ? DRM_MODE_ATOMIC_NONBLOCK : DRM_MODE_ATOMIC_ALLOW_MODESET;
        if (test) request.flags |= DRM_MODE_ATOMIC_TEST_ONLY;
        if (!Io::call(drm, DRM_IOCTL_MODE_ATOMIC, &request))
            return false;
        if (!test) {
            attached = !stop;
            if (!stop) {
                // The commit already owns the buffer. No safe second
                // commit is possible without a verifiable completion.
                lostFence = result < 0;
                fence = result;
            }
        }
        return !lostFence;
    }

public:
    bool prepare(int kms, int iris, const WbRoute &path, uint32_t w, uint32_t h) {
        if (drm != -1 || !path.valid() || kms < 0 ||
            !((w == 1920 && h == 1080) || (w == 3840 && h == 2160)))
            return false;
        drm = kms;
        route = path;
        width = w;
        height = h;
        return pool.prepare(drm, iris, w, h);
    }

    // The source must be ready for scanout and retained while bound.
    // False with failed()==false means wait for a fence or raw dequeue.
    bool submit(uint32_t source, uint64_t timestamp) {
        if (drm < 0 || stopping || fence >= 0 || failed())
            return false;
        const uint32_t destination = pool.begin(timestamp);
        if (!destination) return false;
        if (!source || source == destination ||
            (!attached && !commit(Job::Test,source,destination)) ||
            !commit(attached ? Job::Frame : Job::Start,source,destination)) {
            pool.abort();
            return false;
        }
        pts = timestamp;
        return true;
    }

    int pendingFence() const { return fence; }
    bool failed() const { return lostFence || pool.failed(); }

    // Invoke once when the borrowed fence becomes readable. Retain a
    // failed fence until terminal status is confirmed during retirement.
    bool complete() {
        if (fence < 0 || stopping || failed() || !pool.encode(fence,pts))
            return false;
        Io::drop(fence);
        fence = -1;
        return true;
    }

    bool release(const v4l2_buffer &done) { return pool.release(done); }

    // Also call after partial setup. The caller owns STREAMOFF and drain.
    // Keep all fds and allocations on failure. A lost fence requires device
    // recovery outside this object, never an unverified disable or reuse.
    bool retire(bool irisStopped) {
        stopping = true;
        if (lostFence) return false;
        if (fence >= 0) {
            sync_file_info info{};
            if (!Io::call(fence, SYNC_IOC_FILE_INFO, &info) ||
                (info.status != 1 && info.status >= 0))
                return false;
            Io::drop(fence);
            fence = -1;
        }
        if (attached && !commit(Job::Stop,0,0))
            return false;
        if (!pool.retire(true,irisStopped))
            return false;
        drm = -1;
        stopping = false;
        return true;
    }
};
} // namespace uke
