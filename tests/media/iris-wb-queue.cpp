// SPDX-License-Identifier: GPL-2.0-only
// Replay the slot lifecycle without a scanout, encoder or real DMA-BUF.
#include "iris-wb-queue.hpp"
#include <cassert>
#include <cstdio>

template class uke::IrisWbQueue<3, uke::DeviceIo>;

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
    std::puts("WB2/Iris queue replay: 3600 timestamps per size, reordered completions and fault retirement passed");
}
