#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the Linux IRQ and THP transfer paths with synthetic SPI completions.
set -euo pipefail
src=$(realpath -e "$1/drivers/input/touchscreen/nt36532-uke")
tmp=$(mktemp -d)
trap 'find "$tmp" -depth -delete' EXIT
cd "$tmp"
spi=$src/nt36532-uke-spi.c
protocol=$src/nt36532-uke-protocol.c
extract() {
    sed -n "/^\(static \)\?[a-z_]* $2(/,/^}/p" "$1" >> test.c
}
cat > test.c <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#include "nt36532-uke-protocol.h"
#define READ_ONCE(x) (x)
#define spin_lock_irqsave(lock, flags) ((flags) = 0)
#define spin_unlock_irqrestore(lock, flags) ((void)(flags))
#define lockdep_assert_held(lock) ((void)0)
#define mutex_lock(lock) ((void)0)
#define mutex_unlock(lock) ((void)0)
static void warn_test(const char *fmt, ...) {}
#define dev_warn_ratelimited(dev, ...) warn_test(__VA_ARGS__)
#define queue_work(...) (++boots)
#define trace_uke_touch_scan_enabled() false
#define ktime_get_ns() 0
#define time_after_eq(a, b) ((long)((a) - (b)) >= 0)
#define msecs_to_jiffies(x) (x)
#define IRQ_HANDLED 1
typedef int irqreturn_t;
static unsigned long jiffies;
static int boots, pages, scans, rejects, commands;
static bool pen, reject_matrix;
static u16 counter;
enum fault { OK, HEADER, CHECKSUM, WDT, SHORT, SHUTDOWN, DUPLICATE, BUS_ERROR };
static enum fault fault;
static unsigned faults;
enum transition { SUSPEND, PANEL_OFF, REMOVE };
static int cancel_scan, cancel_page;
static enum transition transition;
static enum fault cancel_result;
static u16 get_unaligned_le16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 get_unaligned_le32(const u8 *p)
{
    return get_unaligned_le16(p) | (u32)get_unaligned_le16(p+2) << 16;
}
static u64 get_unaligned_le64(const u8 *p)
{
    return get_unaligned_le32(p) | (u64)get_unaligned_le32(p+4) << 32;
}
static void put16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
C
{
    grep -E '^#define NVT_UKE_(WIRE_SIZE|IRQ_FALLBACK_MS|STALE_INPUT_MS) |^static bool reuse_scan_page =' "$spi"
    grep '^#define NVT_UKE_CALIBRATION_FRAMES ' "$src/nt36532-uke-matrix.h"
} >> test.c
cat >> test.c <<'C'
struct spi_message { size_t actual_length; };
struct nvt_uke_touch {
    struct nvt_uke_io io;
    struct nvt_uke_touch *spi;
    struct spi_message page_msg, scan_msg;
    u8 tx[NVT_UKE_WIRE_SIZE], rx[NVT_UKE_WIRE_SIZE], *frame;
    struct { int samples; } matrix;
    unsigned long last_progress, last_irq;
    u64 input_packets, page_reuses, io_errors, recovery_attempts, epoch, transfer_epoch;
    u64 checksum_retries, checksum_recovered, checksum_second_reads;
    unsigned watchdog, recovery_budget;
    u16 frame_counter;
    bool booted, firmware_ready, panel_ready, gesture_io, gesture_armed, suspended;
    bool fault, removed, idle_reset, frame_counter_valid, candidate_valid, contacts_active;
    bool pen_scanning, pen_scan_blocked, bark_muted, scan_page_valid, scan_page_blocked;
};
/* Each path invalidates the epoch before draining the threaded IRQ. */
static int cancel_transfer(struct nvt_uke_touch *t, struct spi_message *msg)
{
    switch (transition) {
    case SUSPEND: t->suspended = true; break;
    case PANEL_OFF: t->panel_ready = false; break;
    case REMOVE: t->removed = true; break;
    }
    t->epoch++;
    if (cancel_result == SHORT)
        msg->actual_length--;
    return cancel_result == BUS_ERROR ? -EIO : 0;
}
static int spi_sync(struct nvt_uke_touch *t, struct spi_message *msg)
{
    if (msg == &t->page_msg) {
        assert(t->tx[0] == 0xff);
        msg->actual_length = 3;
        pages++;
        if (cancel_page == pages) return cancel_transfer(t, msg);
        return 0;
    }
    assert(msg == &t->scan_msg);
    scans++;
    msg->actual_length = NVT_UKE_WIRE_SIZE;
    if (cancel_scan == scans) return cancel_transfer(t, msg);
    enum fault event = faults ? (faults--, fault) : OK;
    if (event == BUS_ERROR) return -EIO;
    if (event == SHUTDOWN) t->epoch++;
    if (event == SHORT) msg->actual_length--;
    memset(t->rx, 0, sizeof(t->rx));
    if (event == WDT) { memset(t->frame, 0xfe, 6); return 0; }
    if (event == HEADER) return 0;
    u8 *h = t->frame + 256;
    if (event != DUPLICATE) counter++;
    put16(h, 0x61a5);
    put16(h+2, counter);
    put16(h+8, 0x4bf);
    put16(h+16, ~0x4bfU & 0xffff);
    put16(h+18, 0xffff);
    h[24] = 4; h[48] = 60; h[49] = 40; h[56] = 3;
    u16 sum = 0;
    for (int i = 20; i < 20 + 4 * 0x4bf; i += 2)
        sum -= get_unaligned_le16(h+i);
    put16(h+4, sum);
    put16(h+12, ~sum);
    if (event == CHECKSUM) h[64] ^= 1;
    return 0;
}
#define nvt_transfer(t, size, read, fast) (++commands, 0)
#define nvt_fault(t) ((t)->fault = true)
#define nvt_handle_pen(t, w) (pen)
#define nvt_release_contacts(t) ((t)->contacts_active = false)
#define nvt_sync_pen_scan(t) 0
#define nvt_schedule_poll(t) ((void)0)
#define nvt_gesture_irq(t) ((void)0)
static void delay(void *p, unsigned ms) {}
static void nvt_publish_contacts(struct nvt_uke_touch *t,
                                  struct nvt_uke_frame *frame, int ret, u64 start)
{
    if (ret || reject_matrix) { rejects++; return; }
    assert(frame->counter == counter);
    t->input_packets++;
}
C
for fn in nvt_uke_guard nvt_uke_read nvt_uke_read_frame nvt_uke_watchdog nvt_uke_decode; do
    extract "$protocol" "$fn"
done
for fn in nvt_active nvt_ready nvt_sync nvt_spi_io nvt_read nvt_write nvt_read_contacts nvt_scan_contacts nvt_irq_thread; do
    extract "$spi" "$fn"
done
cat >>test.c <<'C'
static struct nvt_uke_touch t;
static void irq(int expected_pages, int expected_scans, int expected_packets)
{
    int before = pages, reads = scans;
    u64 accepted = t.input_packets;
    jiffies += 7;
    assert(nvt_irq_thread(1, &t) == IRQ_HANDLED);
    assert(pages == before + expected_pages && scans == reads + expected_scans);
    assert(t.input_packets == accepted + expected_packets);
}
static void init(void)
{
    t = (struct nvt_uke_touch){
        .spi = &t, .frame = t.rx + 2, .booted = true, .panel_ready = true,
        .matrix.samples = NVT_UKE_CALIBRATION_FRAMES, .recovery_budget = 1,
        .io = { .context = &t, .read = nvt_read, .write = nvt_write,
                .check_ready = nvt_ready, .delay_ms = delay },
    };
    boots = pages = scans = rejects = commands = faults = 0;
    cancel_scan = cancel_page = 0;
    jiffies = 0;
    irq(1, 1, 1);
}
static void check_cancel(enum transition event)
{
    const enum fault results[] = { OK, SHORT, BUS_ERROR };

    transition = event;
    for (unsigned i = 0; i < sizeof(results) / sizeof(results[0]); i++) {
        cancel_result = results[i];
        for (int retry = 0; retry <= 2; retry++) {
            for (int page = 0; page <= 1; page++) {
                init();
                fault = CHECKSUM;
                faults = retry;
                /* Reuse the first page unless testing explicit page selection. */
                if (page) {
                    t.scan_page_valid = false;
                    cancel_page = pages + retry + 1;
                } else {
                    cancel_scan = scans + retry + 1;
                }
                irq(retry + page, retry + !page, 0);
                assert(t.epoch != t.transfer_epoch && !t.scan_page_valid);
                assert(!t.io_errors && !boots && !t.fault && !rejects);
                assert(t.recovery_budget == 1 && !t.recovery_attempts);
                assert(t.checksum_retries == (retry > 0));
                assert(t.checksum_second_reads == (retry > 1));
                assert(!t.checksum_recovered);
                irq(0, 0, 0);
            }
        }
    }
}
int main(void)
{
    init();
    for (int i = 1; i < 1440; i++) irq(0, 1, 1);
    assert(t.page_reuses == 1439 && pages == 1 && scans == 1440);
    reuse_scan_page = false;
    for (int i = 0; i < 1440; i++) irq(1, 1, 1);
    assert(t.page_reuses == 1439 && pages == 1441 && scans == 2880);
    reuse_scan_page = true;

    u8 cmd = 1;
    assert(!nvt_write(&t, 0x11c450, &cmd, 1, false) && commands == 1);
    irq(1, 1, 1);
    t.gesture_armed = true;
    irq(0, 0, 0);
    t.gesture_armed = false;
    irq(1, 1, 1);
    jiffies += NVT_UKE_IRQ_FALLBACK_MS - 7;
    irq(1, 1, 1);
    irq(1, 1, 1);
    nvt_scan_contacts(&t, false);
    assert(!t.scan_page_valid);
    irq(1, 1, 1);
    t.matrix.samples = 0;
    t.scan_page_valid = false;
    irq(1, 1, 1);
    irq(1, 1, 1);
    t.matrix.samples = NVT_UKE_CALIBRATION_FRAMES;
    irq(1, 1, 1);
    pen = true;
    irq(0, 1, 0);
    pen = false;
    irq(1, 1, 1);
    reject_matrix = true;
    irq(0, 1, 0);
    reject_matrix = false;
    irq(1, 1, 1);
    fault = DUPLICATE; faults = 1;
    irq(0, 1, 0);
    irq(1, 1, 1);

    fault = CHECKSUM; faults = 1;
    irq(1, 2, 1);
    assert(t.checksum_recovered == 1 && !t.scan_page_blocked);
    faults = 3;
    irq(2, 3, 0);
    assert(t.checksum_retries == 2 && t.checksum_second_reads == 1);
    irq(1, 1, 1);
    fault = HEADER; faults = 1;
    irq(1, 2, 1);
    assert(t.scan_page_blocked);
    irq(1, 1, 1);
    init();
    faults = 2;
    irq(1, 2, 0);
    assert(rejects == 1 && t.scan_page_blocked);

    init();
    fault = WDT; faults = 11;
    irq(0, 1, 0);
    for (int i = 1; i < 11; i++) irq(1, 1, 0);
    assert(boots == 1 && !t.booted && t.idle_reset && !t.scan_page_blocked);
    init();
    fault = SHUTDOWN; faults = 1;
    irq(0, 1, 0);
    irq(0, 0, 0);
    assert(!t.io_errors && !boots && !t.scan_page_valid);
    init();
    fault = SHORT; faults = 1;
    irq(0, 1, 0);
    assert(t.io_errors == 1 && t.recovery_attempts == 1 && boots == 1);
    init();
    fault = BUS_ERROR; faults = 1;
    irq(0, 1, 0);
    assert(t.io_errors == 1 && t.recovery_attempts == 1 && boots == 1);
    check_cancel(SUSPEND);
    check_cancel(PANEL_OFF);
    check_cancel(REMOVE);
    puts("PASS THP cancel during 54 page, scan and retry completions");
    puts("PASS synthetic THP: 1440 scans, 1441 vs 2880 messages, fallback and lifecycle cases");
}
C
"${HOSTCC:-cc}" -I"$src" -std=gnu11 -O2 -Wall -Werror test.c -o test
./test

# Exercise the actual game-mode window, readout and bounded frame requests.
cat >test.c <<'C'
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
typedef unsigned long long u64;
struct nvt_uke_touch {
    bool booted, game_known, game_requested;
    unsigned contacts_active, game_boosts, game_samples;
    u64 game_start_ns, game_window_ns;
};
static int profile;
#define UKE_PERFORMANCE 2
#define qcom_uke_power_mode() profile
struct device {struct nvt_uke_touch touch;};
struct device_attribute {int dummy;};
#define dev_get_drvdata(d) (&(d)->touch)
#define guard(x) (void)
#define io_lock game_known
#define nvt_ready(p) 0
#define sysfs_emit sprintf
#define div64_u64(a,b) ((a)/(b))
#define NSEC_PER_SEC 1000000000ULL
C
grep '^#define NVT_GAME_INTERVALS' "$spi" >>test.c
extract "$spi" nvt_game_request
extract "$spi" nvt_game_sample
extract "$spi" game_scan_millihz_show
cat >>test.c <<'C'
int main(void)
{
    char buf[64];
    struct device dev = {0};
    struct nvt_uke_touch *t = &dev.touch;
    assert(game_scan_millihz_show(&dev,NULL,buf) == -EAGAIN);
    t->booted = true;
    assert(!nvt_game_request(t,true,true,true));
    profile = UKE_PERFORMANCE;
    assert(nvt_game_request(t,true,true,true));
    assert(!nvt_game_request(t,false,true,true));
    profile = 0;
    t->game_known = true;
    assert(!nvt_game_request(t,true,true,true));
    t->game_requested = true;
    assert(!nvt_game_request(t,true,false,true));
    assert(!nvt_game_request(t,true,true,false));
    for(int i=0;i<16;i++)
        assert(nvt_game_request(t,true,!i,true) == (i<8));
    assert(!nvt_game_request(t,false,true,true) && !t->game_boosts);
    t->contacts_active = 1;
    assert(!nvt_game_request(t,true,true,true));
    int rates[] = {30,60,90,120,144,180,240,360};
    for(int k=0;k<8;k++) {
        int hz=rates[k];
        t->game_window_ns=0;
        for(int i=0;i<128;i++)
            nvt_game_sample(t,1+i*NSEC_PER_SEC/hz);
        assert(game_scan_millihz_show(&dev,NULL,buf)==-ENODATA);
        nvt_game_sample(t,1+128*NSEC_PER_SEC/hz);
        assert(game_scan_millihz_show(&dev,NULL,buf)>0);
        assert(abs(atoi(buf)-1000*hz)<=1);
        nvt_game_sample(t,1);
        assert(t->game_samples==1);
        t->contacts_active=0;
        nvt_game_sample(t,2);
        assert(!t->game_samples && t->game_window_ns);
        t->contacts_active=1;
    }
    t->game_requested=false;
    assert(game_scan_millihz_show(&dev,NULL,buf)==-ENODATA);
    puts("PASS synthetic game profile, 30-360 Hz windows, lifts, bounded retries");
}
C
"${HOSTCC:-cc}" -std=gnu11 -O2 -Wall -Werror -fsanitize=undefined -fno-sanitize-recover=all -c test.c
gcc -fsanitize=undefined test.o -o test
./test
