// SPDX-License-Identifier: GPL-2.0-only
static void shared_init(u32 w, u32 h)
{
	assert(!owned && !locked && starts == finishes);
	assert(!uke_eva_dme_nv12_layout(w, h, &layout));
	request = (struct uke_eva_motion) {
		.width = w, .height = h, .frame_bytes = layout.total_bytes, .frame = {0, 1},
	};
	for (int i = 0; i < 2; i++) {
		u64 base = UKE_EVA_IOVA_START + (i + 1) * 0x2000000;
		files[i].f_mode = FMODE_READ;
		reservations[i] = (struct dma_resv){};
		exports[i] = (struct dma_buf){
			.refs = 1, .file = &files[i], .resv = &reservations[i],
			.size = request.frame_bytes, .table = { .nents = 2,
				.sg = {{ base, 8192 }, { base + 8192, request.frame_bytes - 8192 }} },
		};
	}
	eva = (struct sm7675_eva_native){};
	fail = NONE;
	powered = submitted = calls = 0;
	fault = false;
}

static void shared_run(int expected, unsigned int power)
{
	struct uke_eva_motion before = request;
	long rc = sm7675_eva_motion_ioctl(&file, UKE_EVA_ESTIMATE_MOTION_DMABUF,
					  (unsigned long)&request);
	assert(rc == expected && powered == power);
	assert(!pins && !calls && !locked && !owned && starts == finishes);
	if (rc)
		assert(!memcmp(&before, &request, sizeof(request)));
	else
		assert(request.flags == 1 && submitted == 2 && request.matrix[8] == 0x3ff0000000000000ULL);
	if (expected == -EOWNERDEAD) {
		assert(eva.held && eva.dma.allocations == 6);
		for (int i = 0; i < 2; i++)
			assert(exports[i].mapped && exports[i].refs == 2 && !reservations[i].locked);
		assert(sm7675_eva_motion_ioctl(&file, UKE_EVA_ESTIMATE_MOTION_DMABUF,
						(unsigned long)&request) == -EBUSY);
		eva_dma_free_dme_pair(&eva.dma);
	} else {
		assert(!eva.held);
	}
	for (int i = 0; i < 2; ++i) {
		assert(exports[i].refs == 1 && !exports[i].attached && !exports[i].mapped);
		assert(!reservations[i].locked);
	}
	assert(!eva.dma.allocations);
}

static void check_imports(void)
{
	const u32 dims[][2] = {{640,480}, {1280,720}, {1920,1080}, {3840,2160}};
	for (unsigned int i = 0; i < ARRAY_SIZE(dims); i++) {
		shared_init(dims[i][0], dims[i][1]);
		shared_run(0,1);
	}
	shared_init(3840,2160);
	assert(request.frame_bytes == 12533760);
	request.frame_bytes = 3840*2160*3/2;
	shared_run(-EMSGSIZE,0);
	shared_init(640,480);
	request.frame[1] = 0;
	shared_run(-EINVAL,0);
	shared_init(640,480);
	exports[1].resv = exports[0].resv;
	shared_run(-EINVAL,0);
	for (int i = 0; i < 2; i++) {
		shared_init(640,480);
		request.frame[i] = 1ULL << 32;
		shared_run(-EBADF,0);
		shared_init(640,480);
		request.frame[i] = 17;
		shared_run(-EBADF,0);
		shared_init(640,480);
		files[i].f_mode = FMODE_WRITE;
		shared_run(-EACCES,0);
		shared_init(640,480);
		exports[i].dynamic = true;
		shared_run(-EOPNOTSUPP,0);
		shared_init(640,480);
		exports[i].size--;
		shared_run(-EMSGSIZE,0);
		shared_init(640,480);
		exports[i].error = -EIO;
		shared_run(-EIO,0);
		shared_init(640,480);
		exports[i].error = -ENOMEM;
		shared_run(-ENOMEM,0);
		shared_init(640,480);
		exports[i].table.sg[0].addr++;
		shared_run(-ERANGE,0);
		shared_init(640,480);
		exports[i].table.sg[0].addr = UKE_EVA_IOVA_END & ~4095ULL;
		shared_run(-ERANGE,0);
		shared_init(640,480);
		exports[i].table.sg[1].addr += 4096;
		shared_run(-EINVAL,0);
		shared_init(640,480);
		exports[i].table.sg[1].len--;
		shared_run(-EINVAL,0);
		shared_init(640,480);
		exports[i].table.sg[0].len = 0;
		shared_run(-EINVAL,0);
		for (int j = 1; j <= 3; ++j) {
			shared_init(640,480);
			reservations[i].deny_check = j;
			shared_run(-EAGAIN, j == 3);
			assert(!submitted);
		}
		for (int j = 1; j <= 2; ++j) {
			shared_init(640,480);
			reservations[i].deny_try = j;
			shared_run(-EAGAIN, j == 2);
			assert(!submitted);
		}
	}
	for (int i = 1; i <= 6; ++i) {
		shared_init(640,480);
		eva.dma.fail_alloc = i;
		shared_run(-ENOMEM,1);
	}
	static const struct { enum failure point; int code; } cases[] = {
		{ACK, ENOLINK}, {OPEN, EREMOTEIO}, {CONFIG, EIO}, {RUN, EIO},
		{FRAME0, EIO}, {FRAME1, EIO}, {STOP, ETIMEDOUT}, {CLOSE, EREMOTEIO},
		{NO_DATA, ENODATA}, {SHUTDOWN, EOWNERDEAD}, {FAULT_AT_STOP, EIO},
	};
	for (unsigned int i = 0; i < ARRAY_SIZE(cases); ++i) {
		shared_init(640,480);
		fail = cases[i].point;
		shared_run(-cases[i].code,1);
	}
	puts("EVA DMA-BUF: four zero-copy layouts, 54 refusals and retained ownership passed");
}
