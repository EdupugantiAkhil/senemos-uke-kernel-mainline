// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the fitted context-fault path with in-memory queues and no MMIO. */
#include <assert.h>
#include <linux/videodev2.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef int64_t s64;
struct notifier_block { int count; };
struct iommu_domain { int id; };
struct device { const char *of_node; };
struct arm_smmu_device { struct device *dev; };
struct arm_smmu_domain { struct iommu_domain domain; struct arm_smmu_device *smmu; };
#define of_device_is_compatible(node, name) (!strcmp(node, name))
#define READ_ONCE(a) (a)
struct arm_smmu_context_fault_info { unsigned long iova; u32 fsynr, cbfrsynra; };
struct uke_camera_master { u32 sid[1], mask; };
static const struct uke_camera_master uke_camera_masters[] = { { { 0x800 }, 0x20 } };
#define ARM_SMMU_CBFRSYNRA_SID 0xffff
#define ARM_SMMU_CB_FSYNR0_WNR 0x10
#define FIELD_GET(mask, v) ((mask) & (v))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define VFE_OUTPUT_ON 6
#define NOTIFY_DONE 0
#define NOTIFY_OK 1
#define WRITE_ONCE(a, b) ((a) = (b))
#define container_of(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
#define spin_lock_irqsave(l, f) do { (f) = 0; assert(!*(l)); *(l) = true; } while (0)
#define spin_unlock_irqrestore(l, f) do { assert(!(f) && *(l)); *(l) = false; } while (0)
#define lockdep_assert_held(l) assert(*(l))
#define dev_err(dev, fmt, ...) do { observed = delta; reports++; } while (0)
#define vb2_is_streaming(q) ((q)->running)
#define vb2_queue_error(q) ((q)->errors++)
struct vb2_queue { bool running; unsigned int errors; };
struct camss_buffer { uint64_t addr[3]; };
typedef uint64_t dma_addr_t;
typedef uint8_t u8;
#define lower_32_bits(n) ((u32)(n))
#define VFE_WM_VIDEO_FULL_Y 0
#define VFE_WM_VIDEO_FULL_C 1
#define VFE_BUS_WM_ADDR_STATUS_0(n) (n)
#define BUS_REG_BASE 0
#define BIT(n) (1U << (n))
#define writel(v, addr) (*(addr) = (v))
enum { VFE_BUS_WM_PACKER_FMT_V3_TP_10, VFE_BUS_WM_PACKER_FMT_V3_PLAIN_8_LSB_MSB_10 };
#define readl(reg) (*(reg))
static bool camss_ife860_is_ubwc(u32 fmt)
{
	return fmt == V4L2_PIX_FMT_QC08C || fmt == V4L2_PIX_FMT_QC10C;
}
struct camss_video {
	struct vb2_queue vb2_q;
	struct v4l2_format active_fmt;
	bool ife860_ubwc;
	struct { struct camss_ife860_ubwc_plane { unsigned int data_offset, meta_stride, frame_size; } plane[2]; } ubwc;
};
struct vfe_output {
	int state, wm_num, stops;
	struct camss_buffer *buf[2];
	struct { unsigned int bus_client, plane; } wm[2];
	struct { unsigned int active_num; } gen2;
	struct camss_video video_out;
};
struct vfe_line { bool dma_fault, pix_stalled; unsigned num_outputs, id; struct vfe_output output[6]; };
struct vfe_device;
struct vfe_hw_ops {
	void (*vfe_output_stop)(struct vfe_device *, struct vfe_output *);
	void (*reg_update)(struct vfe_device *, unsigned);
};
struct resource { const struct vfe_hw_ops *hw_ops; unsigned line_num, vfe_num; };
struct vfe_device { const struct resource *res; struct vfe_line line[4]; bool output_lock; int updates; u32 base[1024]; };
struct camss {
	struct notifier_block fault_nb;
	struct iommu_domain *dma_domain;
	const struct resource *res;
	struct vfe_device vfe[3];
};
static struct camss cam;
static s64 observed;
static unsigned reports;
#define atomic_notifier_call_chain(head, value, data) camss_ife_write_fault(&cam.fault_nb, value, data)
#include "fault.inc"

static void stop(struct vfe_device *vfe, struct vfe_output *out)
{
	assert(vfe->output_lock);
	out->stops++;
}

static void update(struct vfe_device *vfe, unsigned id)
{
	assert(vfe->output_lock && id == 3);
	vfe->updates++;
}

static void exercise(unsigned sid, unsigned size, int offset)
{
	const struct vfe_hw_ops ops = { stop, update };
	const struct resource res = { &ops, 4, 3 };
	struct arm_smmu_domain local = {}, other = {};
	struct camss_buffer buf = { { 0x200000 } };
	struct arm_smmu_context_fault_info f = { buf.addr[0] + size + offset, 0, sid };
	struct vfe_line *line = &cam.vfe[1].line[3];

	cam = (struct camss){ .res = &res, .dma_domain = &local.domain };
	for (unsigned i = 0; i < 3; i++)
		cam.vfe[i].res = &res;
	reports = 0;
	line->id = 3;
	line->num_outputs = 6;
	line->output[0].video_out.active_fmt.fmt.pix_mp.plane_fmt[0].sizeimage = size;
	line->output[0].buf[0] = &buf;
	for (unsigned i = 0; i < 6; i++) {
		line->output[i].state = i == 1 ? 0 : VFE_OUTPUT_ON;
		line->output[i].wm_num = i != 4;
		line->output[i].video_out.vb2_q.running = i != 1;
	}
	qcom_uke_smmu_notify_fault(&local.domain, &f);
	f.fsynr = 0xd0013;
	qcom_uke_smmu_notify_fault(&other.domain, &f);
	f.cbfrsynra = 0x1860;
	qcom_uke_smmu_notify_fault(&local.domain, &f);
	assert(!line->dma_fault && !reports && !cam.vfe[1].updates);
	f.cbfrsynra = sid;
	for (unsigned i = 0; i < 300; i++)
		qcom_uke_smmu_notify_fault(&local.domain, &f);
	assert(reports == 1 && observed == offset && cam.vfe[1].updates == 1);
	assert(line->dma_fault && line->output[0].buf[0] == &buf);
	for (unsigned i = 0; i < 6; i++) {
		assert(line->output[i].stops == (i != 1 && i != 4));
		assert(line->output[i].video_out.vb2_q.errors == (i != 1));
	}
	for (unsigned i = 0; i < 3; i++)
		for (unsigned j = 0; j < 4; j++)
			assert(cam.vfe[i].line[j].dma_fault == (i == 1 && j == 3));
}

static void paired_completion(u32 format)
{
	const struct vfe_hw_ops ops = { stop, update };
	const struct resource res = { &ops, 4, 1 };
	struct vfe_device vfe = { .res = &res, .output_lock = true };
	struct vfe_line *line = &vfe.line[3];
	struct vfe_output *o = &line->output[0];
	struct camss_video *video = &o->video_out;
	struct camss_buffer first = { { 0x400000, 0x600000 } };
	struct camss_buffer second = { { 0x800000, 0xa00000 } };
	unsigned int y = format == V4L2_PIX_FMT_NV12 ? 0 : 0x3000;

	line->id = 3;
	line->num_outputs = 1;
	o->state = VFE_OUTPUT_ON;
	o->wm_num = 2;
	o->wm[1].bus_client = 1;
	o->gen2.active_num = 2;
	o->buf[0] = &first;
	o->buf[1] = &second;
	video->vb2_q.running = true;
	video->active_fmt.fmt.pix_mp.pixelformat = format;
	video->ubwc.plane[0].data_offset = y;
	video->ubwc.plane[1].data_offset = 0x200000;
	assert(!vfe_780_pix_consumed(&vfe, o));
	video->ife860_ubwc = true;
	vfe.base[0] = (first.addr[0] + y) >> 8;
	vfe.base[1] = first.addr[1] >> 8;
	assert(!vfe_780_pix_consumed(&vfe, o));
	for (unsigned int i = 0; i < 2; i++) {
		for (unsigned int bit = 0; bit < 32; bit++) {
			vfe.base[i] ^= 1U << bit;
			assert(vfe_780_pix_consumed(&vfe, o) == -EIO);
			vfe.base[i] ^= 1U << bit;
		}
	}
	o->wm[1].bus_client = 0;
	assert(vfe_780_pix_consumed(&vfe, o) == -EINVAL);
	o->wm[1].bus_client = 1;
	o->buf[1] = NULL;
	assert(vfe_780_pix_consumed(&vfe, o) == -ENOBUFS);
	o->buf[1] = &second;
	vfe.base[1] = second.addr[1] >> 8;
	assert(vfe_780_pix_consumed(&vfe, o) == -EIO);
	vfe_fault_line(&vfe, line, NULL);
	assert(line->pix_stalled && !line->dma_fault);
	assert(o->stops == 1 && vfe.updates == 1 && video->vb2_q.errors == 1);
	assert(o->buf[0] == &first && o->buf[1] == &second);
}

static void check_plane_switch(void)
{
	struct vfe_device vfe = {0};
	struct vfe_output *o = &vfe.line[0].output[0];
	struct camss_video *v = &o->video_out;
	struct v4l2_pix_format_mplane *pix = &v->active_fmt.fmt.pix_mp;

	v->ife860_ubwc = true;
	o->wm_num = 2;
	o->wm[1].plane = o->wm[1].bus_client = 1;
	pix->width = 1632;
	pix->height = 1224;
	pix->plane_fmt[0].bytesperline = 1664;
	pix->pixelformat = V4L2_PIX_FMT_QC08C;
	for (int i = 0; i < 2; i++)
		v->ubwc.plane[i].frame_size = 0x200000 >> i;
	vfe_output_start_pix(&vfe, o);
	for (int i = 0; i < 2; i++) {
		assert(vfe.base[VFE_BUS_WM_UBWC_MODE_CFG(i)] & WM_UBWC_EN);
		assert(vfe.base[VFE_BUS_WM_FRAME_INCR(i)] == 0x2000U >> i);
	}
	vfe.base[VFE_BUS_WM_FULL_ADDR_CFG] = 0xff;
	pix->pixelformat = V4L2_PIX_FMT_NV12;
	vfe_output_start_pix(&vfe, o);
	assert(!vfe.base[VFE_BUS_WM_FULL_ADDR_CFG]);
	for (int i = 0; i < 2; i++) {
		assert(!vfe.base[VFE_BUS_WM_UBWC_MODE_CFG(i)]);
		assert((vfe.base[VFE_BUS_WM_FRAME_INCR(i)] << 8) == (1664U * 1224 >> i));
	}
	puts("IFE860: UBWC to NV12 resets compression, byte offset and both frame increments");
}

#ifdef UKE_EVA_SID
static void exercise_eva_faults(void)
{
	struct device dev = { "qcom,sm7675-usb-smmu" };
	struct arm_smmu_device smmu = { &dev };
	struct arm_smmu_domain eva = { .smmu = &smmu };
	struct arm_smmu_context_fault_info f = { .cbfrsynra = 0x1920 };
	unsigned before = reports;

	assert(!qcom_uke_eva_faulted());
	qcom_uke_smmu_notify_fault(&eva.domain, &f);
	assert(!qcom_uke_eva_faulted());
	dev.of_node = "qcom,sm7675-boot-smmu";
	for (unsigned write = 0; write < 2; write++) {
		uke_eva_dma_faulted = false; /* Fresh fixture for each direction. */
		f.fsynr = write ? ARM_SMMU_CB_FSYNR0_WNR : 0;
		for (u32 sid = 0x1940; sid <= 0x1947; sid++) {
			f.cbfrsynra = sid;
			qcom_uke_smmu_notify_fault(&eva.domain, &f);
		}
		assert(!qcom_uke_eva_faulted());
		f.cbfrsynra = 0x1920;
		qcom_uke_smmu_notify_fault(&eva.domain, &f);
		assert(qcom_uke_eva_faulted());
		f.cbfrsynra = 0x1860;
		qcom_uke_smmu_notify_fault(&eva.domain, &f);
		assert(qcom_uke_eva_faulted() && reports == before);
	}
	puts("EVA SMMU: read and write latched, USB, Iris and camera isolated");
}
#endif

int main(void)
{
	check_plane_switch();
	paired_completion(V4L2_PIX_FMT_NV12);
	paired_completion(V4L2_PIX_FMT_QC08C);
	paired_completion(V4L2_PIX_FMT_QC10C);
	puts("PIX: 3 formats, 192 corrupted addresses, mixed slots and queue starvation rejected");
	for (int i = -1; i <= 1; i++) {
		exercise(0x800, 1634304, i);
		exercise(0x820, 3162112, i);
	}
	puts("IFE write fault: both SIDs, bounds, unrelated domain, repeated IRQs and queue errors passed");
#ifdef UKE_EVA_SID
	exercise_eva_faults();
#endif
}
