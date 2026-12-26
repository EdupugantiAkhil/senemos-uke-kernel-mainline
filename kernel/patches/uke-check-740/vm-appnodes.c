// SPDX-License-Identifier: GPL-2.0-only
/* Only for the isolated ARM64 guest. No host devices or physical buses. */
#include <errno.h>
#include <linux/ntsync.h>
#include <linux/ppp-ioctl.h>
#include <linux/udmabuf.h>
#include <linux/videodev2.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>

#define REQUIRE(test) do { if (!(test)) { \
	fprintf(stderr, "appnodes:%d %s: %s\n", __LINE__, #test, strerror(errno)); \
	return -1; } } while (0)

static int node_wait(const char *path, int present)
{
	struct stat st;

	for (int i = 0; i < 200; i++) {
		if (!stat(path, &st)) {
			if (present && (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode)))
				return 0;
		} else if (!present && errno == ENOENT) {
			return 0;
		}
		usleep(50000);
	}
	fprintf(stderr, "node timeout %s present=%d\n", path, present);
	return -1;
}

static int app_test(void)
{
	struct ntsync_sem_args sem = { .count = 1, .max = 2 };
	int fd = open("/dev/ntsync", O_RDONLY);
	unsigned int add = 1;
	int unit = -1;

	REQUIRE(fd >= 0);
	int obj = ioctl(fd, NTSYNC_IOC_CREATE_SEM, &sem);
	REQUIRE(obj >= 0);
	REQUIRE(!ioctl(obj, NTSYNC_IOC_SEM_RELEASE, &add) && add == 1);
	REQUIRE(!ioctl(obj, NTSYNC_IOC_SEM_READ, &sem) && sem.count == 2);
	REQUIRE(ioctl(obj, NTSYNC_IOC_SEM_RELEASE, &add) < 0 && errno == EOVERFLOW);
	close(obj);
	close(fd);
	puts("PASS ntsync semaphore and overflow");

	long page = sysconf(_SC_PAGESIZE);
	int mem = memfd_create("guest", MFD_ALLOW_SEALING);
	struct udmabuf_create args = { .memfd = mem, .size = page };

	fd = open("/dev/udmabuf", O_RDWR);
	REQUIRE(fd >= 0 && mem >= 0 && !ftruncate(mem, page));
	REQUIRE(ioctl(fd, UDMABUF_CREATE, &args) == -1 && errno == EINVAL);
	REQUIRE(!fcntl(mem, F_ADD_SEALS, F_SEAL_SHRINK));
	int dma = ioctl(fd, UDMABUF_CREATE, &args);
	REQUIRE(dma >= 0);
	char *p = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, dma, 0);
	char val;
	REQUIRE(p != MAP_FAILED);
	p[0] = 42;
	REQUIRE(pread(mem, &val, 1, 0) == 1 && val == 42);
	munmap(p, page);
	close(dma);
	close(mem);
	close(fd);
	puts("PASS udmabuf seal and shared page");
	fd = open("/dev/ppp", O_RDWR);
	REQUIRE(fd >= 0 && !ioctl(fd, PPPIOCNEWUNIT, &unit) && unit >= 0);
	close(fd);
	fd = open("/dev/ublk-control", O_RDWR);
	REQUIRE(fd >= 0);
	close(fd);
	puts("PASS PPP unit and ublk-control open");
	return 0;
}

static int camera_test(void)
{
	struct v4l2_capability caps = {};
	struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT };
	static unsigned char tx[320 * 240 * 2], rx[sizeof(tx)];
	int out = open("/dev/video0", O_RDWR | O_NONBLOCK);

	REQUIRE(out >= 0 && !ioctl(out, VIDIOC_QUERYCAP, &caps));
	REQUIRE(caps.device_caps & V4L2_CAP_VIDEO_OUTPUT);
	REQUIRE(!(caps.device_caps & V4L2_CAP_VIDEO_CAPTURE));
	fmt.fmt.pix.width = 320;
	fmt.fmt.pix.height = 240;
	fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
	REQUIRE(!ioctl(out, VIDIOC_S_FMT, &fmt));
	REQUIRE(fmt.fmt.pix.sizeimage == sizeof(tx));
	REQUIRE(write(out, tx, sizeof(tx)) == sizeof(tx));
	int in = open("/dev/video0", O_RDONLY | O_NONBLOCK);
	REQUIRE(in >= 0 && !ioctl(in, VIDIOC_QUERYCAP, &caps));
	REQUIRE(caps.device_caps & V4L2_CAP_VIDEO_CAPTURE);
	REQUIRE(!(caps.device_caps & V4L2_CAP_VIDEO_OUTPUT));
	REQUIRE(read(in, rx, sizeof(rx)) == sizeof(rx));
	REQUIRE(!memcmp(tx, rx, sizeof(tx)));
	memset(tx, 0x5a, sizeof(tx));
	REQUIRE(write(out, tx, sizeof(tx)) == sizeof(tx));
	REQUIRE(read(in, rx, sizeof(rx)) == sizeof(rx));
	REQUIRE(!memcmp(tx, rx, sizeof(tx)));
	close(in);
	close(out);
	puts("PASS V4L2 exclusive caps and YUYV frame");
	return 0;
}

static int appnodes(void)
{
	if (mount("devtmpfs", "/dev", "devtmpfs", 0, NULL))
		REQUIRE(errno == EBUSY);
	REQUIRE(!app_test());
	REQUIRE(access("/dev/gunyah", F_OK) < 0 && errno == ENOENT);
	REQUIRE(access("/dev/accel/accel0", F_OK) < 0 && errno == ENOENT);
	REQUIRE(access("/dev/cdc-wdm0", F_OK) < 0 && errno == ENOENT);
	REQUIRE(access("/dev/usb/lp0", F_OK) < 0 && errno == ENOENT);
	puts("PASS absent hardware stays absent");
	REQUIRE(!node_wait("/dev/dri/card0", 1));
	REQUIRE(!node_wait("/dev/usbmon0", 1));
	REQUIRE(!camera_test());
	REQUIRE(!node_wait("/dev/sg0", 1));
	REQUIRE(!node_wait("/dev/sr0", 1));
	puts("PASS USB optical drive sg and sr, usbmon and VKMS");
	REQUIRE(!node_wait("/dev/ttyUSB0", 1));
	int fd = open("/dev/ttyUSB0", O_RDWR | O_NOCTTY | O_NONBLOCK);
	REQUIRE(fd >= 0);
	close(fd);
	puts("REMOVE SERIAL");
	fflush(stdout);
	REQUIRE(!node_wait("/dev/ttyUSB0", 0));
	puts("INSERT SERIAL");
	fflush(stdout);
	REQUIRE(!node_wait("/dev/ttyUSB0", 1));
	puts("PASS USB serial open, detach and reattach");
	return 0;
}
