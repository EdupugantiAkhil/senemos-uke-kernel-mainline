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
    puts("PASS USB profiles MTP, PTP, ADB, ACM, invalid input and last close");
    return 0;
}
