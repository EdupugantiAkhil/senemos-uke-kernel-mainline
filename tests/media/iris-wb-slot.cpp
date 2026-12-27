// SPDX-License-Identifier: GPL-2.0-only
// PC-only replay. Uses the real DRM, sync_file and V4L2 ioctl structures.
#include "iris-wb-slot.hpp"
#include <cassert>
#include <cstdio>

template class uke::IrisWbSlot<uke::DeviceIo>;

namespace {
struct Mock {
    static inline unsigned long fail;
    static inline unsigned drops, queued, removed, closed;
    static inline int result;
    static inline uint32_t width, height, bytes, stride, lines;
    static inline v4l2_buffer done;
    static inline bool shortBuffer, busy;
    static inline unsigned badCrop;
    static void reset(uint32_t w, uint32_t h) {
        fail = drops = queued = removed = closed = 0;
        shortBuffer = busy = false;
        badCrop = 0;
        result = 1;
        width = w;
        height = h;
        stride = (w + 127) / 128 * 128;
        lines = (h + 31) / 32 * 32;
        bytes = (stride * lines * 3 / 2 + 4095) / 4096 * 4096;
        done = {};
    }
    static bool ready(int fd) { return fd == 8; }
    static void drop(int fd) { assert(fd == 9); ++drops; }
    static bool call(int fd, unsigned long op, void *arg) {
        if (op == fail)
            return false;
        switch (op) {
        case VIDIOC_G_FMT: {
            auto &f = static_cast<v4l2_format *>(arg)->fmt.pix_mp;
            assert(fd == 4);
            f.pixelformat = V4L2_PIX_FMT_NV12;
            f.num_planes = 1;
            f.width = f.plane_fmt[0].bytesperline = stride;
            f.height = lines;
            f.plane_fmt[0].sizeimage = bytes;
            break;
        }
        case VIDIOC_G_SELECTION: {
            auto &crop = *static_cast<v4l2_selection *>(arg);
            assert(fd == 4 && crop.type == V4L2_BUF_TYPE_VIDEO_OUTPUT);
            assert(crop.target == V4L2_SEL_TGT_CROP);
            crop.r = {0, 0, width, height};
            if (badCrop == 1) crop.r.height = lines;
            if (badCrop == 2) crop.r.width -= 2;
            if (badCrop == 3) crop.r.left = 2;
            if (badCrop == 4) crop.r.top = 2;
            break;
        }
        case VIDIOC_QUERYBUF: {
            auto &buf = *static_cast<v4l2_buffer *>(arg);
            assert(fd == 4 && buf.index == 2 && buf.length == 1);
            buf.m.planes->length = bytes - shortBuffer;
            if (busy)
                buf.flags |= V4L2_BUF_FLAG_QUEUED;
            break;
        }
        case VIDIOC_EXPBUF: {
            auto &exp = *static_cast<v4l2_exportbuffer *>(arg);
            assert(fd == 4 && exp.index == 2 && exp.plane == 0 && exp.flags == (O_RDWR | O_CLOEXEC));
            exp.fd = 9;
            break;
        }
        case DRM_IOCTL_PRIME_FD_TO_HANDLE: {
            auto &request = *static_cast<drm_prime_handle *>(arg);
            assert(fd == 3 && request.fd == 9 && !drops);
            request.handle = 7;
            break;
        }
        case DRM_IOCTL_MODE_ADDFB2: {
            auto &fb = *static_cast<drm_mode_fb_cmd2 *>(arg);
            assert(fd == 3 && fb.pixel_format == DRM_FORMAT_NV12 && drops == 1);
            assert(fb.width == width && fb.height == height);
            assert(fb.pitches[0] == stride && fb.pitches[1] == stride);
            assert(fb.handles[0] == 7 && fb.handles[1] == 7);
            assert(!fb.offsets[0] && fb.offsets[1] == stride * lines);
            fb.fb_id = 42;
            break;
        }
        case SYNC_IOC_FILE_INFO:
            assert(fd == 8);
            static_cast<sync_file_info *>(arg)->status = result;
            break;
        case VIDIOC_QBUF: {
            auto &buf = *static_cast<v4l2_buffer *>(arg);
            assert(fd == 4 && buf.type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
            assert(buf.index == 2 && buf.memory == V4L2_MEMORY_MMAP);
            assert(buf.length == 1 && buf.m.planes->bytesused == bytes);
            assert(result == 1);
            done = buf;
            done.m.planes = nullptr;
            ++queued;
            break;
        }
        case DRM_IOCTL_MODE_RMFB:
            assert(fd == 3 && *static_cast<uint32_t *>(arg) == 42 && !removed);
            ++removed;
            break;
        case DRM_IOCTL_GEM_CLOSE:
            assert(fd == 3 && static_cast<drm_gem_close *>(arg)->handle == 7 && !closed);
            ++closed;
            break;
        default:
            assert(false);
        }
        return true;
    }
};

using Slot = uke::IrisWbSlot<Mock>;

void replay(uint32_t w, uint32_t h) {
    Mock::reset(w,h);
    Slot slot(3,4,2);
    assert(slot.prepare(w,h));
    for (unsigned i = 1; i <= 3600; ++i) {
        const auto previous = Mock::done;
        assert(slot.begin() == 42 && !slot.begin());
        assert(slot.encode(8, uint64_t(i) * 1000000 / 60));
        assert(!slot.begin() && !slot.release(previous));
        auto other = Mock::done;
        other.index++;
        assert(!slot.release(other));
        assert(slot.release(Mock::done) && !slot.release(Mock::done));
    }
    assert(Mock::queued == 3600 && Mock::drops == 1);
    assert(!slot.retire(false,true) && !slot.retire(true,false) && !Mock::removed);
    Mock::fail = DRM_IOCTL_GEM_CLOSE;
    assert(!slot.retire(true,true) && !slot.begin());
    Mock::fail = 0;
    assert(slot.retire(true,true) && Mock::closed == 1 && Mock::removed == 1);
}

void refuse(unsigned long fail, int result, int fence) {
    Mock::reset(1920,1080);
    Slot slot(3,4,2);
    Mock::fail = fail;
    Mock::result = result;
    if (slot.prepare(1920,1080)) {
        assert(slot.begin());
        assert(!slot.encode(fence,1));
    }
    assert(!slot.begin() && !Mock::queued);
    Mock::fail = 0;
    assert(slot.retire(true,true));
    if (fail == DRM_IOCTL_PRIME_FD_TO_HANDLE)
        assert(Mock::drops == 1 && !Mock::closed);
    if (fail == DRM_IOCTL_MODE_ADDFB2)
        assert(Mock::drops == 1 && Mock::closed == 1 && !Mock::removed);
}
}

int main() {
    replay(1920,1080);
    replay(3840,2160);
    for (unsigned bad = 1; bad <= 4; ++bad) {
        Mock::reset(1920,1080);
        Slot mismatched(3,4,2);
        Mock::badCrop = bad;
        assert(!mismatched.prepare(1920,1080) && !Mock::drops);
        assert(!mismatched.begin() && mismatched.retire(true,true));
    }
    const unsigned long ops[] = {VIDIOC_G_FMT, VIDIOC_G_SELECTION, VIDIOC_QUERYBUF, VIDIOC_EXPBUF,
        DRM_IOCTL_PRIME_FD_TO_HANDLE, DRM_IOCTL_MODE_ADDFB2, SYNC_IOC_FILE_INFO, VIDIOC_QBUF};
    for (auto op : ops)
        refuse(op,1,8);
    refuse(0,0,8);
    refuse(0,-ETIMEDOUT,8);
    refuse(0,1,-1);
    for (int n = 0; n < 2; n++) {
        Mock::reset(1920,1080);
        Mock::shortBuffer = n == 0;
        Mock::busy = !Mock::shortBuffer;
        Slot slot(3,4,2);
        assert(!slot.prepare(1920,1080) && !Mock::drops);
    }
    Mock::reset(1920,1080);
    Slot slot(3,4,2);
    assert(!slot.prepare(1919,1080) && slot.prepare(1920,1080));
    assert(slot.begin() && slot.encode(8,10));
    Mock::done.flags |= V4L2_BUF_FLAG_ERROR;
    assert(!slot.release(Mock::done) && !slot.begin());
    Mock::fail = DRM_IOCTL_MODE_RMFB;
    assert(!slot.retire(true,true) && !Mock::closed);
    Mock::fail = 0;
    assert(slot.retire(true,true) && Mock::removed == 1 && Mock::closed == 1);
    std::puts("Iris and WB2 mock queue, fence, replay and release passed");
}
