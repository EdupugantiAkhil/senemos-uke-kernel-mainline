// SPDX-License-Identifier: GPL-2.0-only
// Replay the slot lifecycle without a scanout, encoder or real DMA-BUF.
#include "iris-wb-capture.hpp"
#include <cassert>
#include <cstdio>

template class uke::IrisWbQueue<3, uke::DeviceIo>;
template class uke::IrisWbCapture<3, uke::DeviceIo>;

namespace {
struct Mock {
    static inline uint32_t width, height, visible, bytes, at;
    static inline unsigned imports, exports, queued, dropped, removed, closed;
    static inline bool fb[3], gem[3], busy[3];
    static inline v4l2_buffer output[3];
    static inline int failFb, failRemove, failClose, sync;

    static void reset(unsigned w, unsigned h) {
        for (int i = 0; i < 3; i++)
            assert(!fb[i] && !gem[i]);
        width = w;
        visible = h;
        height = (h + 31) / 32 * 32;
        bytes = (width * height * 3 / 2 + 4095) / 4096 * 4096;
        failFb = failRemove = failClose = -1;
        sync = 1;
        imports = exports = queued = dropped = removed = closed = 0;
    }
    static bool ready(int fd) { return fd == 8; }
    static void drop(int fd) { assert(fd == 12); ++dropped; }
    static bool call(int fd, unsigned long op, void *arg) {
        switch (op) {
        case VIDIOC_G_FMT: {
            auto &f = static_cast<v4l2_format *>(arg)->fmt.pix_mp;
            assert(fd == 4);
            f.width = f.plane_fmt[0].bytesperline = width;
            f.height = height;
            f.num_planes = 1;
            f.pixelformat = V4L2_PIX_FMT_NV12;
            f.plane_fmt[0].sizeimage = bytes;
            break;
        }
        case VIDIOC_G_SELECTION: {
            auto &crop = *static_cast<v4l2_selection *>(arg);
            assert(fd == 4 && crop.type == V4L2_BUF_TYPE_VIDEO_OUTPUT);
            assert(crop.target == V4L2_SEL_TGT_CROP);
            crop.r = {0, 0, width, visible};
            break;
        }
        case VIDIOC_QUERYBUF: {
            auto &b = *static_cast<v4l2_buffer *>(arg);
            at = b.index;
            assert(fd == 4 && at < 3 && !gem[at] && !busy[at]);
            b.m.planes->length = bytes;
            break;
        }
        case VIDIOC_EXPBUF: {
            auto &b = *static_cast<v4l2_exportbuffer *>(arg);
            assert(fd == 4 && at == b.index);
            b.fd = 12;
            ++exports;
            break;
        }
        case DRM_IOCTL_PRIME_FD_TO_HANDLE: {
            auto &p = *static_cast<drm_prime_handle *>(arg);
            assert(fd == 3 && p.fd == 12 && !gem[at]);
            gem[at] = true;
            p.handle = 20 + at;
            ++imports;
            break;
        }
        case DRM_IOCTL_MODE_ADDFB2: {
            auto &f = *static_cast<drm_mode_fb_cmd2 *>(arg);
            assert(fd == 3 && !fb[at] && f.handles[0] == 20 + at);
            assert(f.handles[1] == f.handles[0] && f.offsets[1] == width * height);
            if (failFb == int(at))
                return false;
            fb[at] = true;
            f.fb_id = 70 + at;
            break;
        }
        case SYNC_IOC_FILE_INFO:
            assert(fd == 8);
            static_cast<sync_file_info *>(arg)->status = sync;
            break;
        case VIDIOC_QBUF: {
            auto &b = *static_cast<v4l2_buffer *>(arg);
            assert(fd == 4 && b.index < 3 && !busy[b.index]);
            assert(fb[b.index] && b.m.planes->bytesused == bytes);
            busy[b.index] = true;
            output[b.index] = b;
            output[b.index].m.planes = nullptr;
            ++queued;
            break;
        }
        case DRM_IOCTL_MODE_RMFB: {
            unsigned i = *static_cast<uint32_t *>(arg) - 70;
            assert(fd == 3 && i < 3 && fb[i] && !busy[i]);
            if (failRemove == int(i))
                return false;
            fb[i] = false;
            ++removed;
            break;
        }
        case DRM_IOCTL_GEM_CLOSE: {
            unsigned i = static_cast<drm_gem_close *>(arg)->handle - 20;
            assert(fd == 3 && i < 3 && !fb[i] && gem[i]);
            if (failClose == int(i))
                return false;
            gem[i] = false;
            ++closed;
            break;
        }
        default: assert(false);
        }
        return true;
    }
};

using Pool = uke::IrisWbQueue<3, Mock>;
static constexpr uke::WbRoute path{
    202, 203, 204, 205, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14
};

struct Display : Mock {
    static inline unsigned attempts, starts, writes, stops, fences;
    static inline bool refuseTest, refuseStart, refuseStop, omitFence, refuseInfo;
    static inline bool pending, attached;

    static void setup(unsigned w, unsigned h) {
        Mock::reset(w,h);
        attempts = starts = writes = stops = fences = 0;
        refuseTest = refuseStart = refuseStop = omitFence = refuseInfo = false;
        pending = attached = false;
    }
    static void drop(int fd) {
        if (fd != 8) {
            Mock::drop(fd);
            return;
        }
        assert(attached && pending && sync);
        ++fences;
        pending = false;
    }
    static bool call(int fd, unsigned long op, void *arg) {
        if (op != DRM_IOCTL_MODE_ATOMIC) {
            if (op == SYNC_IOC_FILE_INFO && refuseInfo) return false;
            if (op == DRM_IOCTL_MODE_RMFB || op == DRM_IOCTL_GEM_CLOSE)
                assert(!attached && !pending);
            if (op == VIDIOC_QBUF) assert(attached && pending && sync == 1);
            return Mock::call(fd,op,arg);
        }
        assert(fd == 3 && !pending);
        auto &a = *static_cast<drm_mode_atomic *>(arg);
        auto obj = reinterpret_cast<const uint32_t *>(a.objs_ptr);
        auto count = reinterpret_cast<const uint32_t *>(a.count_props_ptr);
        auto key = reinterpret_cast<const uint32_t *>(a.props_ptr);
        auto val = reinterpret_cast<const uint64_t *>(a.prop_values_ptr);
        assert(!a.reserved && !a.user_data && obj[0] == 203 && obj[1] == 204);
        const bool first = !attached;
        const bool stop = !val[0];
        const bool test = a.flags & DRM_MODE_ATOMIC_TEST_ONLY;
        if (first || stop) {
            assert(a.count_objs == 3 && obj[2] == 202);
            assert(a.flags == (DRM_MODE_ATOMIC_ALLOW_MODESET |
                               (test ? DRM_MODE_ATOMIC_TEST_ONLY : 0)));
        } else {
            assert(a.count_objs == 2 && a.flags == DRM_MODE_ATOMIC_NONBLOCK);
        }
        unsigned i = 0;
        auto take = [&](unsigned k) {
            assert(key[i] == k);
            return val[i++];
        };
        if (stop) {
            assert(attached && !test && count[0] == 2 && count[1] == 1 && count[2] == 2);
            assert(!take(4) && !take(3) && !take(3) && !take(1) && !take(2));
            if (refuseStop) return false;
            ++stops;
            attached = false;
            return true;
        }
        assert(take(4) == 301 + writes % 2);
        if (first) {
            assert(count[0] == 10 && count[1] == (test ? 2u : 3u) && count[2] == 2);
            assert(take(3) == 202 && !take(5) && !take(6));
            assert(take(7) == width << 16 && take(8) == visible << 16);
            assert(!take(9) && !take(10) && take(11) == width && take(12) == visible);
            assert(take(3) == 202);
        } else {
            assert(!test && count[0] == 1 && count[1] == 2);
        }
        unsigned dst = take(13) - 70;
        assert(dst == writes % 3 && fb[dst] && !busy[dst]);
        auto ptr = test ? nullptr : reinterpret_cast<int32_t *>(take(14));
        if (first) assert(take(1) == 1 && take(2) == 205);
        if (test) {
            ++attempts;
            return !refuseTest;
        }
        assert(ptr && *ptr == -1 && attempts == 1);
        if (refuseStart) return false;
        if (first) ++starts;
        attached = pending = true;
        ++writes;
        if (!omitFence) *ptr = 8;
        return true;
    }
};
using Capture = uke::IrisWbCapture<3,Display>;
static void stream(unsigned w, unsigned h) {
    Display::setup(w,h);
    Capture s;
    auto invalid = path;
    invalid.wbFence = path.wbFb;
    assert(!s.prepare(3,4,invalid,w,h));
    assert(s.prepare(3,4,path,w,h) && !s.prepare(3,4,path,w,h));
    for (unsigned n = 0; n < 3600; ++n) {
        uint64_t pts = uint64_t(n+1) * 1000000 / 60;
        assert(s.submit(301+n%2,pts) && s.pendingFence() == 8);
        assert(!s.submit(303,pts+1) && !s.failed());
        assert(s.complete() && !s.complete() && s.pendingFence() == -1);
        if (n%3 == 2) {
            assert(!s.submit(302,pts+1) && !s.failed());
            for (unsigned i : {2,0,1}) {
                Display::busy[i] = false;
                assert(s.release(Display::output[i]));
            }
        }
    }
    assert(Display::writes == 3600 && Display::fences == 3600 && Display::queued == 3600);
    assert(Display::imports == 3 && Display::starts == 1 && Display::attempts == 1);
    assert(!s.retire(false) && Display::stops == 1 && !Display::removed);
    assert(s.retire(true) && Display::stops == 1 && Display::removed == 3);
}
static void streamErrors() {
    for (int i = 0; i < 7; ++i) {
        Display::setup(1920,1080);
        Capture s;
        assert(s.prepare(3,4,path,1920,1080));
        Display::refuseTest = i == 0;
        Display::refuseStart = i == 1;
        if (i <= 2) {
            assert(!s.submit(i == 2 ? 70 : 301,1) && s.failed());
            assert(!Display::writes && s.retire(true) && !Display::stops);
            continue;
        }
        assert(s.submit(301,1));
        Display::sync = i == 3 ? 0 : -ETIMEDOUT;
        Display::refuseInfo = i == 4;
        if (i != 6) assert(!s.complete() && s.failed() && !s.submit(302,2));
        if (i == 3 || i == 4) {
            assert(!s.retire(true) && !Display::fences && !Display::stops);
            Display::sync = -ETIMEDOUT;
            Display::refuseInfo = false;
        }
        Display::refuseStop = true;
        assert(!s.retire(true) && Display::fences == 1 && !Display::removed);
        Display::refuseStop = false;
        assert(s.retire(true) && Display::removed == 3 && !Display::queued);
    }
    // No fence after a successful commit means the device still owns
    // the DMA target. No more requests, even on an attempted teardown.
    Display::setup(1920,1080);
    Capture s;
    assert(s.prepare(3,4,path,1920,1080));
    Display::omitFence = true;
    assert(!s.submit(301,1) && s.failed() && !s.submit(302,2) && !s.retire(true));
    assert(Display::attached && !Display::queued && !Display::stops && !Display::removed);
}


static void cycle(unsigned w, unsigned h) {
    Pool pool;
    Mock::reset(w,h);
    assert(pool.prepare(3,4,w,h));
    assert(Mock::imports == 3 && Mock::dropped == 3);
    for (unsigned n = 0; n < 3600; n += 3) {
        for (unsigned i = 0; i < 3; i++) {
            uint64_t pts = uint64_t(n + i + 1) * 1000000 / 60;
            assert(pool.begin(pts) == 70 + i && !Mock::busy[i]);
            assert(!pool.begin(pts + 1));
            assert(pool.encode(8,pts));
        }
        assert(!pool.begin(uint64_t(n+4) * 1000000 / 60) && !pool.failed());
        for (unsigned i : {2, 0, 1}) {
            Mock::busy[i] = false;
            assert(pool.release(Mock::output[i]));
        }
    }
    assert(Mock::imports == 3 && Mock::exports == 3 && Mock::queued == 3600);
    assert(!pool.retire(true,false) && !pool.retire(false,true));
    assert(!pool.begin(61000000) && Mock::removed == 0);
    assert(pool.retire(true,true) && Mock::removed == 3 && Mock::closed == 3);
}

static void failures() {
    for (int step = 0; step < 3; step++) {
        Pool pool;
        Mock::reset(3840,2160);
        Mock::failFb = step;
        assert(!pool.prepare(3,4,3840,2160) && pool.failed());
        assert(!pool.begin(1) && pool.retire(true,true));
        assert(int(Mock::closed) == step+1 && int(Mock::removed) == step);
    }
    for (int step = 0; step < 6; step++) {
        Mock::reset(1920,1080);
        Pool pool;
        assert(pool.prepare(3,4,1920,1080) && pool.begin(1));
        if (step == 0) {
            pool.abort();
        } else if (step == 1) {
            Mock::sync = -ETIMEDOUT;
            assert(!pool.encode(8,1));
        } else if (step == 2) {
            assert(!pool.encode(8,2));
        } else {
            assert(pool.encode(8,1));
            auto done = Mock::output[0];
            if (step == 3) done.timestamp.tv_usec++;
            if (step == 4) done.flags |= V4L2_BUF_FLAG_ERROR;
            if (step == 5) done.index = 3;
            assert(!pool.release(done));
        }
        assert(pool.failed() && !pool.begin(3) && !pool.retire(false,true));
        Mock::busy[0] = false; // successful STREAMOFF
        Mock::failRemove = 1;
        Mock::failClose = 2;
        assert(!pool.retire(true,true) && Mock::closed == 1 && Mock::removed == 2);
        Mock::failRemove = Mock::failClose = -1;
        assert(pool.retire(true,true) && Mock::closed == 3 && Mock::removed == 3);
    }
}

static void interleave() {
    Mock::reset(1920,1080);
    Pool pool;
    assert(pool.prepare(3,4,1920,1080));
    assert(pool.begin(2) == 70 && pool.encode(8,2));
    const auto stale = Mock::output[0];
    assert(pool.begin(3) == 71);
    Mock::busy[0] = false;
    assert(pool.release(stale) && pool.encode(8,3));
    assert(pool.begin(4) == 72 && pool.encode(8,4));
    assert(pool.begin(5) == 70 && pool.encode(8,5));
    assert(!pool.release(stale) && pool.failed() && !pool.begin(6));
    for (auto &busy : Mock::busy)
        busy = false;
    assert(pool.retire(true,true));
    Mock::reset(1920,1080);
    assert(pool.prepare(3,4,1920,1080) && pool.begin(1) == 70);
    assert(pool.encode(8,1));
    assert(!pool.begin(1) && pool.failed());
    Mock::busy[0] = false;
    assert(pool.retire(true,true));
}
} // namespace

int main() {
    cycle(1920,1080);
    cycle(3840,2160);
    interleave();
    failures();
    stream(1920,1080);
    stream(3840,2160);
    streamErrors();
    std::puts("Atomic WB2 and Iris: 7200 mock commits, fence ownership and detach failures passed");
    std::puts("WB2/Iris queue replay: 3600 timestamps per size, reordered completions and fault retirement passed");
}
