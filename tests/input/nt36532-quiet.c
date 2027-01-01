// SPDX-License-Identifier: GPL-2.0-only
/* Synthetic host test. No panel data or firmware is needed. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nt36532-uke-matrix.h"

int reference_process(struct nvt_uke_matrix *, const struct nvt_uke_frame *,
		      u16, u16, struct nvt_uke_contacts *);
void reference_reset(struct nvt_uke_matrix *);
void reference_wet(struct nvt_uke_matrix *, bool);
bool nvt_uke_quiet_adapt(const u8 *, const s32 *, s32 *, size_t, s32);

/* Some host libcore archives retain an unwind reference with panic=abort. */
void rust_eh_personality(void)
{
	abort();
}

bool decline(const u8 *data, const s32 *prev, s32 *next, size_t size, s32 floor)
{
	assert(data && prev && next && next != prev);
	assert(size == NVT_UKE_NODES && floor == NVT_UKE_PEAK_UP);
	return false;
}

static struct nvt_uke_matrix got, ref;
static struct nvt_uke_contacts output;
static _Alignas(2) u8 packet[NVT_UKE_NODES * 2 + 1];
static struct nvt_uke_frame frame = { .matrix_le = packet, .scan_mode = 4 };
static unsigned int runs, swapped, contacts, dense, holds;
static u32 state = 7;

static u32 random_word(void)
{
	state = state * 1664525U + 1013904223U;
	return state;
}

static void put(unsigned int i, int v)
{
	assert(i < NVT_UKE_NODES && v >= INT16_MIN && v <= INT16_MAX);
	packet[2 * i] = (u8)v;
	packet[2 * i + 1] = (u8)((u16)v >> 8);
}

static void compare(void)
{
	struct nvt_uke_contacts a, b;
	bool calibrated = got.samples == NVT_UKE_CALIBRATION_FRAMES;
	int rc;

	memset(&a, 0x5a, sizeof(a));
	memset(&b, 0x5a, sizeof(b));
	rc = reference_process(&ref, &frame, 65535, 65535, &a);
	assert(nvt_uke_matrix_process(&got, &frame, 65535, 65535, &b) == rc);
	assert(!memcmp(&a, &b, sizeof(a)));
	output = b;
	assert(got.quiet == ref.quiet && got.samples == ref.samples);
	assert(got.wet.counter == ref.wet.counter);
	assert(got.wet.counter_valid == ref.wet.counter_valid);
	assert(got.wet.hold_frames == ref.wet.hold_frames);
	assert(got.wet.dense_frames == ref.wet.dense_frames);
	assert(got.wet_filter_enabled == ref.wet_filter_enabled);
	assert(got.edge_palm_filter == ref.edge_palm_filter);
	assert(!ref.reference_in_delta);
	assert(!memcmp(ref.reference, got.reference_in_delta ? got.delta : got.reference,
		       sizeof(ref.reference)));
	if (rc == 0 && calibrated && got.quiet == 0)
		assert(!memcmp(ref.delta, got.delta, sizeof(ref.delta)));
	swapped += got.reference_in_delta;
	contacts += rc == 0 && a.active != 0;
	dense += got.wet.dense_frames != 0;
	holds += got.wet.hold_frames != 0;
	runs++;
	frame.counter++;
}

static void reset(bool wet, bool edge)
{
	reference_reset(&ref);
	nvt_uke_matrix_reset(&got);
	assert(!got.reference_in_delta && !ref.reference_in_delta);
	reference_wet(&ref, wet);
	nvt_uke_matrix_set_wet_filter(&got, wet);
	got.edge_palm_filter = ref.edge_palm_filter = edge;
}

static void prepare(void)
{
	unsigned int i;

	for (i = 0; i < NVT_UKE_COLUMNS; i++)
		got.columns[i] = ref.columns[i] = 100 * i;
	for (i = 0; i < NVT_UKE_ROWS; i++)
		got.rows[i] = ref.rows[i] = 100 * i;
	for (i = 0; i < NVT_UKE_NODES; i++)
		put(i, 0);
}

static void exercise_alignment(void)
{
	unsigned int last = NVT_UKE_NODES - 1;
	int i;

	/* An odd address must use the byte-safe C path, even mid-adaptation. */
	assert(!nvt_uke_quiet_adapt(packet + 1, got.reference, got.delta,
				    NVT_UKE_NODES, NVT_UKE_PEAK_UP));
	for (i = 0; i < 2; i++) {
		reset(true, true);
		got.samples = ref.samples = NVT_UKE_CALIBRATION_FRAMES;
		got.quiet = ref.quiet = 63;
		put(last, -62);
		compare();
		assert(got.reference_in_delta);
		if (i)
			put(last, NVT_UKE_PEAK_UP);
		memmove(packet + 1, packet, NVT_UKE_NODES * 2);
		frame.matrix_le = packet + 1;
		compare();
		assert(!got.reference_in_delta && (got.quiet == 0) == i);
		memset(packet, 0, sizeof(packet));
		frame.matrix_le = packet;
	}
}

static void exercise_boundaries(void)
{
	unsigned int i;
	int value;

	/* A first peak may appear after any length of provisional writes. */
	reset(true, true);
	got.samples = ref.samples = NVT_UKE_CALIBRATION_FRAMES;
	for (i = 0; i < NVT_UKE_NODES; i++) {
		got.quiet = ref.quiet = 63;
		compare();
		assert(got.reference_in_delta);
		put(i, NVT_UKE_PEAK_UP);
		compare();
		assert(!got.reference_in_delta && !got.quiet);
		put(i, 0);
	}
	/* Exercise rounding towards zero on both sides of every Q5 boundary. */
	for (value = -95; value <= 95; value++) {
		unsigned int last = NVT_UKE_NODES - 1;

		reset(false, false);
		got.samples = ref.samples = NVT_UKE_CALIBRATION_FRAMES;
		got.quiet = ref.quiet = 63;
		got.reference[last] = ref.reference[last] = value;
		put(last, value / 32 + NVT_UKE_PEAK_UP - 1);
		compare();
		assert(got.reference_in_delta);
		put(last, ref.reference[last] / 32 + NVT_UKE_PEAK_UP);
		compare();
		assert(!got.reference_in_delta && !got.quiet);
		put(last, 0);
	}
}

static void exercise_span(void)
{
	unsigned int i, last = NVT_UKE_NODES - 1;

	reset(false, false);
	got.samples = ref.samples = NVT_UKE_CALIBRATION_FRAMES;
	got.quiet = ref.quiet = 63;
	memset(got.parent, 0x80, sizeof(got.parent));
	compare();
	assert(got.reference_in_delta && !output.active);
	put(0, 120);
	put(1, 40);
	put(last - 1, 40);
	put(last, 130);
	compare();
	assert(output.active == 3 && output.peak[0] == 120 && output.peak[1] == 130);
	assert(output.y[0] == 0 && output.y[1] == UINT16_MAX);
	put(0, 0);
	put(1, 0);
	compare();
	assert(output.active == 1 && output.peak[0] == 130);
	put(last - 1, 39);
	compare();
	assert(!output.active);
	put(last - 1, 0);
	put(last, 0);
	for (i = 0; i <= NVT_UKE_CONTACTS; i++) {
		put(i * 113, 110);
		put(i * 113 + 1, 50);
	}
	compare();
	assert(!output.active);
	put(NVT_UKE_CONTACTS * 113, 0);
	compare();
	assert(output.active == (1U << NVT_UKE_CONTACTS) - 1);
	prepare();
}

static void exercise_extremes(void)
{
	unsigned int i;

	/* The helper must also tolerate the full signed accumulator range. */
	reset(true, true);
	got.reference[0] = INT32_MIN;
	got.reference[1] = INT32_MAX;
	put(0, INT16_MAX);
	put(1, INT16_MIN);
	assert(nvt_uke_quiet_adapt(packet, got.reference, got.delta, NVT_UKE_NODES,
				   INT32_MAX));
	assert(got.delta[0] == INT32_MIN + ((int64_t)INT16_MAX * 32 - INT32_MIN) / 64);
	assert(got.delta[1] == INT32_MAX + ((int64_t)INT16_MIN * 32 - INT32_MAX) / 64);
	reset(true, true);
	got.samples = ref.samples = NVT_UKE_CALIBRATION_FRAMES;
	got.quiet = ref.quiet = 63;
	for (i = 0; i < NVT_UKE_NODES; i++) {
		got.reference[i] = ref.reference[i] = INT16_MAX * 32;
		put(i, INT16_MIN);
	}
	compare();
	assert(got.reference_in_delta && !output.active);
	reset(true, true);
	got.samples = ref.samples = NVT_UKE_CALIBRATION_FRAMES;
	got.quiet = ref.quiet = 63;
	for (i = 0; i < NVT_UKE_NODES; i++)
		got.reference[i] = ref.reference[i] = INT16_MIN * 32;
	compare();
	put(1701, INT16_MAX);
	put(1702, INT16_MAX);
	compare();
	assert(output.active == 1 && output.peak[0] == UINT16_MAX);
	prepare();
}

static void exercise_sequences(void)
{
	unsigned int round, f, i;
	int v;

	for (round = 0; round < 32; round++) {
		reset(round & 1, round & 2);
		frame.counter = 65411;
		for (f = 0; f < 464; f++) {
			frame.scan_mode = (f & 1) ? 2 : 4;
			for (i = 0; i < NVT_UKE_NODES; i++) {
				v = (int)(random_word() >> 27) - 16;
				if (f >= 149 && f < 158 && i % 121 == 61)
					v += 1200;
				if (f >= 257 && f < 270)
					v = (int)(random_word() >> 16) - 32768;
				if (f >= 372 && f < 381 && i / 2 == round * 25)
					v += 160;
				put(i, v);
			}
			if (f == 137 || f == 153)
				frame.counter--;
			if (f == 205)
				frame.counter += 3;
			if (f == 128) {
				frame.scan_mode = 0;
				compare();
				frame.scan_mode = 4;
				got.rows[7] = ref.rows[7] = 0;
				compare();
				got.rows[7] = ref.rows[7] = 700;
			}
			if (f == 234) {
				reference_wet(&ref, !ref.wet_filter_enabled);
				nvt_uke_matrix_set_wet_filter(&got, !got.wet_filter_enabled);
			}
			compare();
		}
	}
}

static void scan(void)
{
	frame.counter++;
	assert(!nvt_uke_matrix_process(&got, &frame, 6000, 4000, &output));
}

static void wake_replay(void)
{
	memset(&got, 0, sizeof(got));
	prepare();
	frame.matrix_le = packet;
	frame.scan_mode = 4;
	got.samples = NVT_UKE_CALIBRATION_FRAMES;
	for (unsigned int i = 0; i < NVT_UKE_NODES; i++)
		put(i, 42);
	for (unsigned int i = 121; i < 175; i += 4)
		put(i, 96);
	for (unsigned int i = 0; i < NVT_QUIET_FRAMES - 1; i++)
		scan();
	assert(got.reference[0] == 0);
	frame.counter++;
	scan();
	assert(got.shift_frames == 1);
	put(0, 39);
	scan();
	assert(!got.shift_frames);
	put(0, 100);
	scan();
	assert(!got.shift_frames);
	put(0, 42);
	got.pen_guard = true;
	scan();
	assert(!got.shift_frames);
	got.pen_guard = false;
	got.wet.hold_frames = 2;
	scan();
	assert(!got.shift_frames);
	got.wet.hold_frames = 0;
	for (unsigned int i = 0; i < NVT_QUIET_FRAMES; i++)
		scan();
	put(1850, 200);
	put(1851, 160);
	scan();
	assert(output.active == 1);
}
static void wake_validation(void)
{
	for (unsigned int trial = 0; trial < 1000; trial++) {
		memset(&got, 0, sizeof(got));
		prepare();
		for (unsigned int i = 0; i < NVT_UKE_NODES; i++) {
			got.delta[i] = 10000 * 32;
			put(i, 10000);
		}
		nvt_uke_matrix_reset(&got);
		got.wake_check = true;
		frame.counter = 65533;
		for (unsigned int i = 0; i < 4; i++) {
			if (i == trial % 4) {
				switch (trial % 5) {
				case 1:
					put(NVT_UKE_NODES - 1, 10150);
					break;
				case 2:
					put(0, 9960);
					break;
				case 3:
					got.pen_guard = true;
					break;
				case 4:
					if (i)
						frame.counter++;
					else
						got.wet.hold_frames = 2;
					break;
				}
			}
			scan();
			got.pen_guard = false;
			put(0, 10000);
			put(NVT_UKE_NODES - 1, 10000);
		}
		assert(!got.wake_check);
		if (!(trial % 5)) {
			assert(got.samples == 32 && got.reference[0] == 320000);
			put(1250, 10150);
			put(1251, 10120);
			scan();
			assert(output.active == 1);
		} else {
			assert(got.samples == 4);
			for (unsigned int i = 4; i < 32; i++)
				scan();
			assert(got.reference[0] == 320000 - (trial % 5 == 2 ? 40 : 0));
			assert(got.reference[NVT_UKE_NODES - 1] ==
			       320000 + (trial % 5 == 1 ? 150 : 0));
		}
	}
	puts("1000 synthetic wake sequences, 200 accepted and 800 full calibrations");
}

int main(void)
{
	prepare();
	assert(!nvt_uke_quiet_adapt(NULL, got.reference, got.delta, NVT_UKE_NODES, 70));
	assert(!nvt_uke_quiet_adapt(packet, NULL, got.delta, NVT_UKE_NODES, 70));
	assert(!nvt_uke_quiet_adapt(packet, got.reference, NULL, NVT_UKE_NODES, 70));
	assert(!nvt_uke_quiet_adapt(packet, got.reference, got.delta, NVT_UKE_NODES - 1, 70));
	assert(!nvt_uke_quiet_adapt(packet, got.reference, got.delta, NVT_UKE_NODES + 1, 70));
	exercise_alignment();
	exercise_boundaries();
	exercise_span();
	exercise_extremes();
	exercise_sequences();
	wake_replay();
	wake_validation();
	assert(contacts && swapped && dense && holds);
	printf("%u frames, %u alternate, %u contacts, %u dense, %u held wet filter\n",
	       runs, swapped, contacts, dense, holds);
}
