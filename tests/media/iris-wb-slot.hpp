// SPDX-License-Identifier: GPL-2.0-only
// One test slot shared by standalone WB2 and an admitted Iris OUTPUT queue.
// Caller owns dedicated DRM and V4L2 file descriptions, serializes the slot,
// checks the returned mode and drains both engines before closing the fds.
// Lifetime is one queue allocation. No CPU mapping of the image.
#pragma once
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/sync_file.h>
#include <linux/videodev2.h>
#include <drm.h>
#include <drm_fourcc.h>
#include <drm_mode.h>

namespace uke {
struct DeviceIo {
    static bool call(int fd, unsigned long op, void *arg) {
        int rc;
        do {
            rc = ioctl(fd, op, arg);
        } while (rc < 0 && errno == EINTR);
        return rc == 0;
    }
    static bool ready(int fd) {
        pollfd p{fd, POLLIN, 0};
        return fd >= 0 && poll(&p, 1, 2000) == 1 && p.revents == POLLIN;
    }
    static void drop(int fd) { close(fd); }
};

template<class Io = DeviceIo> class IrisWbSlot {
    enum class State { Empty, Available, Writing, Encoding, Failed };
    State state = State::Empty;
    int drm, iris;
    uint32_t index, fb = 0, handle = 0, length = 0;
    uint64_t pts = 0;
    static constexpr auto raw = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;

    v4l2_buffer output(v4l2_plane &plane) const {
        v4l2_buffer buf{};
        buf.type = raw;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = index;
        buf.length = 1;
        buf.m.planes = &plane;
        return buf;
    }

public:
    IrisWbSlot(int kms, int video, uint32_t slot) : drm(kms), iris(video), index(slot) {}
    IrisWbSlot(const IrisWbSlot &) = delete;
    IrisWbSlot &operator=(const IrisWbSlot &) = delete;

    // Export each Iris allocation once, and import the identical object
    // into KMS. Never repurpose an already queued or mapped queue slot.
    bool prepare(uint32_t w, uint32_t h) {
        if (state != State::Empty || drm < 0 || iris < 0 || drm == iris ||
            !w || !h || w > 4096 || h > 2304 || ((w | h) & 1))
            return false;
        state = State::Failed;
        v4l2_format fmt{};
        fmt.type = raw;
        if (!Io::call(iris, VIDIOC_G_FMT, &fmt))
            return false;
        const auto &f = fmt.fmt.pix_mp;
        const uint32_t stride = (w + 127) & ~127u;
        const uint32_t lines = (h + 31) & ~31u;
        const uint32_t uv = stride * lines;
        length = (uv + uv / 2 + 4095) & ~4095u;
        if (f.pixelformat != V4L2_PIX_FMT_NV12 || f.num_planes != 1 ||
            f.width != stride || f.height != lines ||
            f.plane_fmt[0].bytesperline != stride || f.plane_fmt[0].sizeimage != length)
            return false;
        // G_FMT describes the padded allocation. A 1088-line surface
        // alone cannot tell us whether Iris will encode 1080 or 1088.
        v4l2_selection crop{};
        crop.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        crop.target = V4L2_SEL_TGT_CROP;
        if (!Io::call(iris, VIDIOC_G_SELECTION, &crop) ||
            crop.r.left || crop.r.top || crop.r.width != w || crop.r.height != h)
            return false;
        v4l2_plane plane{};
        auto buf = output(plane);
        if (!Io::call(iris, VIDIOC_QUERYBUF, &buf) ||
            (buf.flags & (V4L2_BUF_FLAG_QUEUED | V4L2_BUF_FLAG_MAPPED |
                          V4L2_BUF_FLAG_DONE | V4L2_BUF_FLAG_ERROR)) ||
            plane.length < length || plane.data_offset)
            return false;
        v4l2_exportbuffer exp{};
        exp.type = raw;
        exp.index = index;
        exp.flags = O_RDWR | O_CLOEXEC;
        exp.fd = -1;
        if (!Io::call(iris, VIDIOC_EXPBUF, &exp) || exp.fd < 0)
            return false;
        drm_prime_handle prime{};
        prime.fd = exp.fd;
        bool imported = Io::call(drm, DRM_IOCTL_PRIME_FD_TO_HANDLE, &prime);
        Io::drop(exp.fd);
        if (!imported || !prime.handle)
            return false;
        handle = prime.handle;
        drm_mode_fb_cmd2 desc{};
        desc.width = w;
        desc.height = h;
        desc.pixel_format = DRM_FORMAT_NV12;
        desc.handles[0] = desc.handles[1] = handle;
        desc.pitches[0] = desc.pitches[1] = stride;
        desc.offsets[1] = uv;
        if (!Io::call(drm, DRM_IOCTL_MODE_ADDFB2, &desc) || !desc.fb_id)
            return false;
        fb = desc.fb_id;
        state = State::Available;
        return true;
    }

    // Return the FB number only once per idle period. A rejected commit
    // or a missing fence requires explicit teardown, never blind reuse.
    uint32_t begin() {
        if (state != State::Available)
            return 0;
        state = State::Writing;
        return fb;
    }

    // Borrow the caller's out-fence. POLLIN also occurs on a failed fence.
    bool encode(int fence, uint64_t timeUs) {
        if (state != State::Writing)
            return false;
        state = State::Failed;
        sync_file_info info{};
        if (!timeUs || timeUs <= pts || !Io::ready(fence) ||
            !Io::call(fence, SYNC_IOC_FILE_INFO, &info) || info.status != 1)
            return false;
        v4l2_plane plane{};
        auto buf = output(plane);
        plane.length = plane.bytesused = length;
        buf.field = V4L2_FIELD_NONE;
        buf.timestamp.tv_sec = timeUs / 1000000;
        buf.timestamp.tv_usec = timeUs % 1000000;
        if (!Io::call(iris, VIDIOC_QBUF, &buf))
            return false;
        pts = timeUs;
        state = State::Encoding;
        return true;
    }

    // Use the OUTPUT dequeue, not the compressed bitstream completion.
    bool release(const v4l2_buffer &done) {
        if (state != State::Encoding || done.type != raw || done.index != index ||
            done.memory != V4L2_MEMORY_MMAP)
            return false;
        if (done.timestamp.tv_sec != static_cast<decltype(done.timestamp.tv_sec)>(pts / 1000000) ||
            done.timestamp.tv_usec != static_cast<decltype(done.timestamp.tv_usec)>(pts % 1000000))
            return false;
        if (done.flags & (V4L2_BUF_FLAG_ERROR | V4L2_BUF_FLAG_QUEUED)) {
            state = State::Failed;
            return false;
        }
        state = State::Available;
        return true;
    }

    // Only after KMS detach and Iris STREAMOFF have both succeeded.
    bool retire(bool detached, bool stopped) {
        if (!detached || !stopped)
            return false;
        state = State::Failed;
        if (fb && !Io::call(drm, DRM_IOCTL_MODE_RMFB, &fb))
            return false;
        fb = 0;
        drm_gem_close gem{};
        gem.handle = handle;
        if (handle && !Io::call(drm, DRM_IOCTL_GEM_CLOSE, &gem))
            return false;
        handle = 0;
        state = State::Empty;
        pts = 0;
        return true;
    }
};
}
