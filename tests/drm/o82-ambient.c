// SPDX-License-Identifier: GPL-2.0-only
/* Host fixture for the actual O82 ambient worker and DRM commit decisions. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;

static unsigned int checks, failures, expectations;
#define CHECK(x) do {						\
	checks++;						\
	if (!(x)) {						\
		fprintf(stderr, "line %d: %s\n", __LINE__, #x);	\
		failures++;					\
	}							\
} while (0)
#define EXPECT(x) do { expectations++; CHECK(x); } while (0)

struct work_struct { int unused; };
struct device_node { int unused; };
struct device { struct device_node *of_node; };
struct dsi { struct device dev; };
struct drm_modeset_acquire_ctx { int unused; };
struct drm_atomic_commit {
	struct drm_modeset_acquire_ctx *acquire_ctx;
	bool allow_modeset;
};
struct drm_connector { int refs; };
struct drm_crtc { unsigned int gamma_size; };
struct drm_connector_state {
	struct drm_crtc *crtc;
	bool hdr_output_metadata;
	int colorspace;
};
struct drm_color_lut { uint16_t red, green, blue; };
struct drm_property_blob {
	unsigned int length;
	struct drm_color_lut *data;
};
struct drm_crtc_state {
	bool active, ctm, degamma_lut;
	unsigned int connector_mask;
	struct drm_property_blob *gamma_lut;
};
struct iio_channel { int unused; };
struct o82_panel {
	struct dsi *dsi[1];
	struct drm_connector *ambient_connector;
	bool removing;
#include "state.h"
};

static struct o82_panel panel;
static struct device_node node;
static struct dsi dsi = { .dev.of_node = &node };
static struct drm_connector connector;
static struct drm_crtc crtc = { .gamma_size = 1024 };
static struct drm_connector_state mock_output;
static struct drm_crtc_state current;
static struct drm_atomic_commit commit;
static struct iio_channel sensor;
static u32 applied, queued, o82_balance;
static unsigned int warnings, writes, reads, pending;
static u64 mock_time;
static int reading, error, commit_error, warning_status;
static bool detach;

#define BIT(n) (1U << (n))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define min_t(t, a, b) min((t)(a), (t)(b))
#define clamp_t(t, a, lo, hi) min((t)(hi), max((t)(lo), (t)(a)))
#define div_u64(a, b) ((a) / (b))
#define DIV_ROUND_CLOSEST(a, b) (((s32)(a) + ((s32)(a) >= 0 ? (b)/2 : -(b)/2)) / (b))
#define READ_ONCE(x) (x)
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define IS_ERR(p) ((intptr_t)(p) < 0)
#define to_delayed_work(w) (w)
#define container_of(work, t, m) ((void)(work), &panel)
#define mutex_lock(l) ((void)0)
#define mutex_unlock(l) ((void)0)
#define msecs_to_jiffies(ms) (ms)
#define queue_delayed_work(q, w, delay) (pending = (delay))
#define dev_warn_ratelimited(dev, format, status) ((void)(dev), warning_status = (status), ++warnings)
#define of_parse_phandle(n, prop, idx) (n)
#define of_device_is_compatible(n, compat) true
#define of_node_put(n) ((void)(n))
#define fwnode_iio_channel_get_by_name(input, name) (&sensor)
#define iio_channel_release(channel) ((void)(channel))
#define ktime_get_boottime_seconds() mock_time
#define DRM_MODE_COLORIMETRY_DEFAULT 0
#define drm_color_lut_extract(v, bits) ((unsigned int)(v) >> (16 - (bits)))
#define drm_atomic_commit_alloc(dev) (&commit)
#define drm_modeset_acquire_init(l, flags) ((void)(l))
#define drm_atomic_get_connector_state(s, c) (&mock_output)
#define drm_atomic_get_crtc_state(s, c) (&current)
#define drm_connector_mask(c) 1U
#define drm_connector_get(c) (++(c)->refs)
#define drm_connector_put(c) (--(c)->refs)
#define drm_atomic_crtc_needs_modeset(s) false
#define drm_atomic_commit_clear(s) ((void)(s))
#define drm_modeset_backoff(l) (-EDEADLK)
#define drm_atomic_commit_put(s) ((s)->acquire_ctx = NULL)
#define drm_modeset_drop_locks(l) ((void)(l))
#define drm_modeset_acquire_fini(l) ((void)(l))
#define qcom_uke_dpu_panel_balance(s, c) applied

static int iio_read_channel_raw(struct iio_channel *channel, int *value)
{
	CHECK(channel == &sensor);
	reads++;
	if (detach)
		panel.ambient_generation++;
	*value = reading;
	return error;
}

static int qcom_uke_dpu_set_panel_balance(struct drm_crtc_state *state,
					 struct drm_connector *conn,
					 unsigned int red, unsigned int blue)
{
	CHECK(state == &current && conn == &connector);
	CHECK(red <= 4096 && blue <= 4096);
	queued = red | (blue << 16);
	return 0;
}

static int drm_atomic_commit(struct drm_atomic_commit *state)
{
	CHECK(!state->allow_modeset);
	if (commit_error)
		return commit_error;
	applied = queued;
	writes++;
	return 0;
}

#include "worker.h"

static void step(u64 timestamp, int value, int err)
{
	mock_time = timestamp;
	reading = value;
	error = err;
	commit.allow_modeset = true;
	pending = 0;
	o82_ambient_work(NULL);
	CHECK(!connector.refs);
	if (o82_balance_adapts(o82_balance) && !detach)
		CHECK(pending == 10000);
}

static void start(void)
{
	warnings = writes = reads = applied = queued = commit_error = 0;
	detach = false;
	warning_status = 0;
	mock_output = (struct drm_connector_state){ .crtc = &crtc };
	current = (struct drm_crtc_state){ .active = true, .connector_mask = 1 };
	panel = (struct o82_panel){
		.dsi = { &dsi }, .ambient_connector = &connector, .ambient_on = true,
	};
	o82_balance = O82_BALANCE_AUTOMATIC | (100U << O82_BALANCE_STRENGTH_SHIFT);
}

static void tinted(void)
{
	start();
	step(1, 1000, 0);
	EXPECT(!applied && !writes);
	step(11, 2000, 0);
	EXPECT(applied == O82_AMBIENT_STEP && writes == 1);
	step(21, 2000, 0);
	EXPECT(applied == 2 * O82_AMBIENT_STEP);
}

static void outage(void)
{
	tinted();
	step(45, 0, -ENODATA);
	EXPECT(panel.ambient_reference == 1000 && applied && !warnings);
	step(46, 0, -ENODATA);
	EXPECT(!applied && !panel.ambient_filtered && !panel.ambient_reference);
	EXPECT(warnings == 1 && warning_status == -ENODATA);
	step(56, 0, -ENODATA);
	EXPECT(warnings == 1);
	step(66, 3500, 0);
	EXPECT(!applied && panel.ambient_reference == 3500);
	step(76, 1500, 0);
	EXPECT(applied == O82_AMBIENT_STEP << 16);

	/* Valid data can be the first event after a long suspend. */
	tinted();
	step(55, 3000, 0);
	EXPECT(!applied && panel.ambient_reference == 3000);
	step(65, 3000, 0);
	EXPECT(!applied && !warnings);

	/* An unsuccessful atomic restoration must not be recorded as applied. */
	tinted();
	commit_error = -EAGAIN;
	step(47, 0, -ENODEV);
	EXPECT(applied == 2 * O82_AMBIENT_STEP && warning_status == -ENODEV);
	commit_error = 0;
	step(57, 2800, 0);
	EXPECT(!applied && panel.ambient_reference == 2800 && warnings == 1);

	/* A rejected first refresh after suspend cannot seed the next interval. */
	tinted();
	commit_error = -EAGAIN;
	step(47, 2000, 0);
	EXPECT(applied == 2 * O82_AMBIENT_STEP && !panel.ambient_reference);
	commit_error = 0;
	step(57, 3500, 0);
	EXPECT(!applied && panel.ambient_reference == 3500 && !warnings);
	step(67, 7000, 0);
	EXPECT(applied == O82_AMBIENT_STEP);

	/* A connector generation change invalidates an in-flight read. */
	tinted();
	detach = true;
	step(51, 3000, 0);
	EXPECT(panel.ambient_reference == 1000 && applied == 2 * O82_AMBIENT_STEP);
	EXPECT(!pending && !warnings);
}

static void manual(void)
{
	start();
	o82_balance |= 10U | (20U << O82_BALANCE_BLUE_SHIFT);
	u32 gains = o82_balance_gain(o82_balance, 0, 0) |
		     (o82_balance_gain(o82_balance, O82_BALANCE_BLUE_SHIFT, 0) << 16);
	step(10, 0, -ENODEV);
	step(40, 0, -ENODEV);
	step(50, 0, -ENODEV);
	EXPECT(applied == gains && writes == 1 && !warnings);
	step(60, 2500, 0);
	step(70, 5000, 0);
	step(80, 5000, 0);
	EXPECT(applied != gains);
	step(105, 0, 0);
	EXPECT(applied == gains && warnings == 1 && warning_status == -ENODATA);
	step(115, 0, -ENODATA);
	EXPECT(applied == gains && warnings == 1);
	unsigned int n = reads;
	o82_balance &= ~O82_BALANCE_AUTOMATIC;
	step(125, 4800, 0);
	EXPECT(reads == n && applied == gains && !panel.ambient_reference);
}

static void foreign_state(void)
{
	tinted();
	mock_output.hdr_output_metadata = true;
	step(31, 2000, 0);
	EXPECT(!applied);
	step(60, 0, -ENODATA);
	EXPECT(!warnings && !applied);
	mock_output.hdr_output_metadata = false;
	step(70, 2500, 0);
	EXPECT(!applied && panel.ambient_reference == 2500);
	step(80, 6000, 0);
	EXPECT(applied == O82_AMBIENT_STEP);
	current.ctm = true;
	step(90, 6000, 0);
	EXPECT(!applied);
	current.ctm = false;
	current.connector_mask = 3;
	step(100, 6000, 0);
	EXPECT(!applied);
	current.connector_mask = 1;
	current.degamma_lut = true;
	step(110, 6000, 0);
	EXPECT(!applied);
	current.degamma_lut = false;
	mock_output.colorspace = 1;
	step(120, 6000, 0);
	EXPECT(!applied);
}

int main(void)
{
	outage();
	manual();
	foreign_state();
	printf("O82 ambient worker: %u expectations, %u total checks, %u failures\n",
	       expectations, checks, failures);
	return failures != 0;
}
