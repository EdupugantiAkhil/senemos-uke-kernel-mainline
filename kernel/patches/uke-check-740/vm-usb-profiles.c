// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the bridge ABI without an external UDC or access to user files. */
#include <errno.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>

#define SELECT_PROFILE _IOW('g', 135, uint32_t)
#define MTP 0x554b0001U
#define PTP 0x554b0002U
#define ADB 0x554b0003U
static int profile_value(const char *path, unsigned value)
{
    char buf[32], result[32] = {0};
    int n = snprintf(buf, sizeof(buf), "%u\n", value);
    int fd = open(path, O_WRONLY);
    if (fd < 0 || write(fd, buf, n) != n || close(fd)) {
        perror(path);
        return -1;
    }
    fd = open(path, O_RDONLY);
    if (fd < 0 || read(fd, result, sizeof(result)) != n ||
        memcmp(buf, result, n) || close(fd)) {
        printf("Invalid configfs readback for %s\n", path);
        return -1;
    }
    return 0;
}

static int webcam_profile(unsigned width, unsigned height, unsigned fps,
                          unsigned packet, unsigned burst)
{
    static const char *const dirs[] = {
        "control/header/h", "streaming/uncompressed/yuyv",
        "streaming/uncompressed/yuyv/qvga", "streaming/header/h",
    };
    static const char *const links[][2] = {
        {"control/header/h", "control/class/fs/h"},
        {"control/header/h", "control/class/ss/h"},
        {"streaming/uncompressed/yuyv", "streaming/header/h/yuyv"},
        {"streaming/header/h", "streaming/class/fs/h"},
        {"streaming/header/h", "streaming/class/hs/h"},
        {"streaming/header/h", "streaming/class/ss/h"},
    };
    unsigned interval = (10000000 + fps/2) / fps;
    if (mkdir("uvc.usb0", 0700) || chdir("uvc.usb0") ||
        profile_value("streaming_interval", 1) ||
        profile_value("streaming_maxpacket", packet) ||
        profile_value("streaming_maxburst", burst))
        return -1;
    for (unsigned i = 0; i < sizeof(dirs)/sizeof(*dirs); i++)
        if (mkdir(dirs[i], 0700)) { perror(dirs[i]); return -1; }
    if (chdir(dirs[2]) || profile_value("wWidth", width) ||
        profile_value("wHeight", height) ||
        profile_value("dwMaxVideoFrameBufferSize", width*height*2) ||
        profile_value("dwDefaultFrameInterval", interval) ||
        profile_value("dwFrameInterval", interval) ||
        profile_value("dwMinBitRate", width*height*16*fps) ||
        profile_value("dwMaxBitRate", width*height*16*fps) ||
        chdir("../../../.."))
        return -1;
    for (unsigned i = 0; i < sizeof(links)/sizeof(*links); i++) {
        char target[256];
        snprintf(target, sizeof(target), "/cfg/usb_gadget/uke_session/functions/uvc.usb0/%s", links[i][0]);
        if (symlink(target, links[i][1])) { perror(links[i][1]); return -1; }
    }
    for (unsigned i = sizeof(links)/sizeof(*links); i > 0; i--)
        if (unlink(links[i-1][1]))
            return -1;
    for (unsigned i = sizeof(dirs)/sizeof(*dirs); i > 0; i--)
        if (rmdir(dirs[i-1]))
            return -1;
    if (chdir("..") || rmdir("uvc.usb0"))
        return -1;
    printf("PASS UVC configfs %ux%u %u FPS\n", width, height, fps);
    return 0;
}

static int display_parameters(void)
{
    static const char *const names[] = {
        "a732_ifpc_trial", "o82_hdr10_trial", "cliffs_wb_dnsc",
        "o82_live_render_size", "dp_dsc_adaptive_bpp", "dp_mst_dsc_adaptive_bpp",
    };
    if (mkdir("/sys", 0700) || mount("none", "/sys", "sysfs", MS_NOSUID|MS_NOEXEC|MS_NODEV, NULL))
        return -1;
    for (unsigned i = 0; i < sizeof(names)/sizeof(*names); i++) {
        char path[128], value[8];
        snprintf(path, sizeof(path), "/sys/module/msm/parameters/%s", names[i]);
        int fd = open(path, O_RDONLY);
        if (fd < 0 || read(fd, value, sizeof(value)) < 1 || value[0] != "NYYYYN"[i] || close(fd)) {
            printf("Bad option %s\n", path);
            return -1;
        }
    }
    puts("PASS MSM display and GPU parameter readback");
    return 0;
}


static int profile_error(int fd, uint32_t profile, int expected)
{
    if (ioctl(fd, SELECT_PROFILE, &profile) != -1 || errno != expected) {
        printf("Unexpected profile result for %x, errno %d, expected %d\n",
               profile, errno, expected);
        return -1;
    }
    return 0;
}

static int select_transport(uint32_t profile)
{
    int fd = open("/ffs/ep0", O_RDONLY);

    if (fd < 0 || profile_error(fd, profile, EBADF) || close(fd))
        return -1;
    fd = open("/ffs/ep0", O_RDWR);
    if (fd < 0 || profile_error(fd, 0, EINVAL) ||
        profile_error(fd, profile == ADB ? MTP : ADB, EINVAL) ||
        ioctl(fd, SELECT_PROFILE, NULL) != -1 || errno != EFAULT ||
        !access("/ffs/ep1", F_OK))
        return -1;
    if (ioctl(fd, SELECT_PROFILE, &profile) ||
        profile_error(fd, profile, EBUSY))
        return -1;
    for (int i = 1; i <= 4; ++i) {
        char ep[] = "/ffs/ep0";
        ep[7] += i;
        if ((!access(ep, F_OK)) != (i <= (profile == ADB ? 2 : 3)))
            return -1;
    }
    if (close(fd) || !access("/ffs/ep1", F_OK))
        return -1;
    return 0;
}

static int usb_profiles(void)
{
    unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOEXEC;

    if (mkdir("/cfg", 0700) || mkdir("/ffs", 0700) ||
        mount("none", "/cfg", "configfs", flags, NULL) ||
        mkdir("/cfg/usb_gadget/uke_session", 0700) ||
        chdir("/cfg/usb_gadget/uke_session/functions") ||
        mkdir("acm.gs0", 0700) || access("acm.gs0/port_num", R_OK) ||
        mkdir("ffs.mtp", 0700) || mkdir("ffs.adb", 0700) ||
        mount("mtp", "/ffs", "functionfs", flags, NULL) ||
        select_transport(MTP) || select_transport(PTP) ||
        select_transport(MTP) || umount("/ffs") ||
        mount("adb", "/ffs", "functionfs", flags, NULL) ||
        select_transport(ADB) || select_transport(ADB) ||
        umount("/ffs")) {
        perror("USB transport profile");
        return -1;
    }
    if (display_parameters() || webcam_profile(320,240,5,1024,0) ||
        webcam_profile(640,480,30,3072,0) || webcam_profile(1280,720,30,1024,7) ||
        webcam_profile(1920,1080,30,2048,7) || webcam_profile(1920,1080,60,3072,11)) {
        perror("Webcam or panel options");
        return -1;
    }
    puts("PASS USB profiles MTP, PTP, ADB, ACM, invalid input and last close");
    return 0;
}
