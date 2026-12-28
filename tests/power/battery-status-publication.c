/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t u64;
#define NSEC_PER_SEC 1000000000ULL
#define UEVENT_BUFFER_SIZE 2048
struct kobj_uevent_env { int buflen; char buf[UEVENT_BUFFER_SIZE]; };
#include "comparison.inc"

struct work_struct { int unused; };
struct delayed_work { struct work_struct work; bool queued; u64 due; };
struct power_supply {
    unsigned count, emitted;
    int status, last_status;
    unsigned char property;
    struct power_supply_refresh refresh;
};
struct pmic_glink_session { u64 endpoint, charger; };
struct kernfs_node { unsigned notifications, puts; };
struct qcom_battmgr_uke_transaction {
    struct kernfs_node *observation_node;
    struct pmic_glink_session ready_session, request_session;
    int lock;
    bool suspended, removing, desynced, pending;
    unsigned generation, firmware_generation, source_generation;
};
struct qcom_battmgr {
    struct pmic_glink_session client;
    struct work_struct protection_event_work, pen_event_work;
    int variant, lock, error, dev, ack, initial_service_wait, charge_screen_nb;
    bool service_up, initial_service_done, charge_screen_registered;
    struct delayed_work battery_status_work;
    u64 battery_status_deadline;
    bool battery_status_pending;
    struct work_struct enable_work, publish_battery_work;
    struct power_supply *bat_psy, *usb_psy, *wls_psy;
    struct qcom_battmgr_uke_transaction transaction;
    struct { u64 invalidation_ns; void *owner; } control;
    struct { bool valid; } info;
};
struct device { struct qcom_battmgr *driver; };
struct pmic_glink_hdr { uint32_t owner, type, opcode; };
struct qcom_battmgr_message { struct pmic_glink_hdr hdr; uint32_t notification; };

enum { QCOM_BATTMGR_UKE = 1, SERVREG_SERVICE_STATE_UP = 1 };
static u64 now_ticks;
static unsigned warnings, errors, queue_calls;
static unsigned held;
#define IS_BUILTIN(x) 0
#define IS_ENABLED(x) 0
#define fallthrough __attribute__((fallthrough))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, value) ((x) = (value))
#define smp_store_release(p, value) (*(p) = (value))
#define le32_to_cpu(x) (x)
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define to_delayed_work(ptr) container_of(ptr, struct delayed_work, work)
#define lockdep_assert_held(p) assert(*(p) == 1 && held == 1)
#define spin_lock_irqsave(p, f) do { (f) = 0; assert(!*(p) && !held); *(p) = 1; held++; } while (0)
#define spin_unlock_irqrestore(p, f) do { assert((f) == 0 && *(p) && held == 1); *(p) = 0; held--; } while (0)
#define dev_warn(...) (++warnings)
#define dev_err(...) (++errors)
#define dev_get_drvdata(p) ((p)->driver)
#define system_wq ((void *)0)
#define ktime_get_boottime_ns() (now_ticks * 4000000)
#define get_jiffies_64() (now_ticks)
#define time_before64(a, b) ((int64_t)((a) - (b)) < 0)
#define msecs_to_jiffies(ms) (((ms) + 3) / 4)
#define wake_up_all(p) ((void)(p))
#define complete(p) ((void)(p))
#define put_pid(p) ((void)(p))
#define uke_o82_charge_screen_unregister(p) ((void)(p))
#define mutex_lock(p) (assert(!held && !*(p)), ++*(p))
#define mutex_unlock(p) (assert(!held && *(p) == 1), --*(p))

static bool schedule_delayed_work(struct delayed_work *work, unsigned long delay)
{
    assert(held == 1);
    if (work->queued)
        return false;
    work->queued = true;
    work->due = now_ticks + delay;
    return true;
}

static void mod_delayed_work(void *queue, struct delayed_work *work, unsigned long delay)
{
    assert(!queue && held == 1);
    work->queued = false;
    schedule_delayed_work(work, delay);
}

static void cancel_delayed_work_sync(struct delayed_work *work)
{
    assert(!held);
    work->queued = false;
}

static void schedule_work(struct work_struct *work) { assert(held == 1); (void)work; }
static void cancel_work_sync(struct work_struct *work) { assert(!held); (void)work; }
static bool qcom_battmgr_uke_publish_late(struct qcom_battmgr *b) { return b->variant == QCOM_BATTMGR_UKE; }
static void qcom_battmgr_uke_queue_battery(struct qcom_battmgr *b) { assert(!b->bat_psy); queue_calls++; }
static void power_supply_changed(struct power_supply *battery)
{
    assert(!held && battery);
    battery->count++;
    battery->emitted++;
    battery->refresh.len = 0;
    battery->last_status = battery->status;
}

/* The observer stays pinned under tx->lock. Only release it after unlock. */
static void sysfs_notify_dirent(struct kernfs_node *node)
{
    assert(held && !node->puts);
    node->notifications++;
}

static void sysfs_put(struct kernfs_node *node)
{
    assert(!held && !node->puts);
    node->puts++;
}

static unsigned protection_events, pen_events, refreshes;
static void uke_queue_pen_event(struct qcom_battmgr *b)
{
    assert(!held && b->variant == QCOM_BATTMGR_UKE);
    pen_events++;
}

static void power_supply_refresh_status(struct power_supply *battery)
{
    struct kobj_uevent_env env = { .buflen = 3 };
    assert(!held && battery);
    /* A second property after a NUL exercises the binary comparison. */
    env.buf[0] = (char)battery->status;
    env.buf[2] = (char)battery->property;
    refreshes++;
    battery->count++;
    battery->last_status = battery->status;
    if (!power_supply_same_status(&battery->refresh, &env, ktime_get_boottime_ns()))
        battery->emitted++;
}
static void qcom_battmgr_uke_queue_protection_event(struct qcom_battmgr *b)
{
    assert(b->usb_psy);
    protection_events++;
}
static void uke_fw_charge(bool up) { assert(held == 1); }
static struct pmic_glink_session pmic_glink_client_session(struct pmic_glink_session session)
{
    assert(held == 1);
    return session;
}

#include "implementation.inc"

static void run_due_work(struct qcom_battmgr *battmgr, u64 when)
{
    assert(when >= now_ticks);
    now_ticks = when;
    if (battmgr->battery_status_work.queued && battmgr->battery_status_work.due <= when) {
        battmgr->battery_status_work.queued = false;
        qcom_battmgr_uke_battery_status_worker(&battmgr->battery_status_work.work);
    }
}

static void notify(struct qcom_battmgr *battmgr, uint32_t value)
{
    struct qcom_battmgr_message message = { .notification = value };

    qcom_battmgr_notification(battmgr, &message, sizeof(message));
}

static void test_lifecycle(void)
{
    struct power_supply battery = {}, usb = {}, wireless = {};
    struct kernfs_node observer = {};
    struct qcom_battmgr battmgr = {
        .variant = QCOM_BATTMGR_UKE,
        .service_up = true,
        .bat_psy = &battery,
        .usb_psy = &usb,
        .wls_psy = &wireless,
    };
    struct device dev = { .driver = &battmgr };
    const u64 interval = msecs_to_jiffies(500);
    unsigned reports;

    battmgr.transaction.observation_node = &observer;
    now_ticks = 1000;
    notify(&battmgr, NOTIF_BAT_STATUS);
    assert(battery.count == 1 && !battmgr.battery_status_work.queued);
    run_due_work(&battmgr, 1020);
    notify(&battmgr, NOTIF_BAT_STATUS);
    run_due_work(&battmgr, 1100);
    battery.status = 1;
    notify(&battmgr, NOTIF_BAT_STATUS);
    assert(battery.count == 1 && battmgr.battery_status_work.due == 1000 + interval);
    run_due_work(&battmgr, 1000 + interval);
    assert(battery.count == 2 && battery.last_status == 1 && refreshes == 1);

    notify(&battmgr, NOTIF_BAT_STATUS);
    assert(battery.count == 2 && battmgr.battery_status_work.due == 1000 + 2 * interval);
    battmgr.info.valid = true;
    notify(&battmgr, NOTIF_BAT_INFO);
    assert(!battmgr.info.valid && battery.count == 3);
    notify(&battmgr, NOTIF_BAT_CHARGING_STATE);
    notify(&battmgr, NOTIF_BAT_PROPERTY);
    notify(&battmgr, 0x50);
    notify(&battmgr, 0x10080);
    assert(battery.count == 7 && pen_events == 1 && refreshes == 1);
    notify(&battmgr, NOTIF_USB_PROPERTY);
    notify(&battmgr, NOTIF_WLS_PROPERTY);
    assert(usb.count == 1 && wireless.count == 1 && protection_events == 1);
    assert(battmgr.battery_status_work.due == 1000 + 2 * interval);

    assert(qcom_battmgr_suspend(&dev) == 0);
    assert(!battmgr.battery_status_work.queued && battmgr.battery_status_pending);
    notify(&battmgr, NOTIF_BAT_STATUS);
    assert(battery.count == 7);
    assert(qcom_battmgr_resume(&dev) == 0);
    run_due_work(&battmgr, now_ticks);
    assert(battery.count == 8);
    notify(&battmgr, NOTIF_BAT_STATUS);
    qcom_battmgr_pdr_notify(&battmgr, 0);
    run_due_work(&battmgr, now_ticks + interval);
    assert(battery.count == 8 && battmgr.battery_status_pending);
    qcom_battmgr_pdr_notify(&battmgr, SERVREG_SERVICE_STATE_UP);
    run_due_work(&battmgr, now_ticks);
    assert(battery.count == 9 && !battmgr.battery_status_pending);

    notify(&battmgr, NOTIF_BAT_STATUS);
    now_ticks += interval + 1;
    notify(&battmgr, NOTIF_BAT_STATUS);
    notify(&battmgr, NOTIF_BAT_STATUS);
    run_due_work(&battmgr, now_ticks);
    assert(battery.count == 10 && battmgr.battery_status_work.queued);
    assert(battmgr.battery_status_work.due == now_ticks + interval);
    /* Suspend, resume and two PDR transitions. */
    assert(observer.notifications == 4 && !observer.puts);
    qcom_battmgr_uke_stop(&battmgr);
    assert(!battmgr.transaction.observation_node);
    assert(observer.notifications == 5 && observer.puts == 1);
    qcom_battmgr_pdr_notify(&battmgr, SERVREG_SERVICE_STATE_UP);
    assert(observer.notifications == 5 && observer.puts == 1);
    run_due_work(&battmgr, now_ticks + interval);
    assert(battery.count == 10 && !battmgr.battery_status_work.queued);

    battmgr.variant = 0;
    reports = battery.count;
    notify(&battmgr, NOTIF_BAT_STATUS);
    notify(&battmgr, NOTIF_BAT_STATUS);
    assert(battery.count == reports + 2);
    battmgr.bat_psy = NULL;
    notify(&battmgr, NOTIF_BAT_STATUS);
    assert(queue_calls == 1);
    struct qcom_battmgr_message malformed = {};
    qcom_battmgr_notification(&battmgr, &malformed, sizeof(malformed) - 1);
    notify(&battmgr, 0xff);
    assert(warnings == 1 && errors == 1);
}

static void test_repeated_status(void)
{
    struct power_supply battery = {};
    struct qcom_battmgr battmgr = {
        .variant = QCOM_BATTMGR_UKE,
        .service_up = true,
        .bat_psy = &battery,
    };
    const u64 interval = msecs_to_jiffies(500);

    now_ticks = 1000;
    for (unsigned index = 0; index < 32; index++) {
        run_due_work(&battmgr, 1000 + index * msecs_to_jiffies(250));
        notify(&battmgr, NOTIF_BAT_STATUS);
    }
    run_due_work(&battmgr, now_ticks + interval);
    assert(battery.count == 17 && !battmgr.battery_status_pending);
    printf("Generic battery status: 32 inputs, %u publications at HZ=250.\n", battery.count);
}

static void test_direct_refresh(void)
{
    struct power_supply battery = {};
    struct qcom_battmgr b = {
        .variant = QCOM_BATTMGR_UKE,
        .service_up = true,
        .bat_psy = &battery,
    };
    struct device dev = { .driver = &b };
    const u64 interval = msecs_to_jiffies(500);
    unsigned before = refreshes;

    now_ticks = 10000;
    for (unsigned i = 0; i < 10; ++i) {
        run_due_work(&b, 10000 + i * interval);
        notify(&b, NOTIF_BAT_STATUS);
        assert(!b.battery_status_work.queued);
        assert(battery.count == i + 1);
    }
    /* First notification, first refresh, and two 2-second heartbeats. */
    printf("Unchanged status at 500 ms: %u kernel notifications, %u user events.\n",
           battery.count, battery.emitted);
    fflush(stdout);
    assert(battery.emitted == 4 && refreshes == before + 9);

    now_ticks += interval;
    battery.property++;
    notify(&b, NOTIF_BAT_STATUS);
    assert(battery.emitted == 5);
    now_ticks += interval;
    battery.status++;
    notify(&b, NOTIF_BAT_STATUS);
    assert(battery.emitted == 6);
    notify(&b, NOTIF_BAT_PROPERTY);
    notify(&b, NOTIF_BAT_CHARGING_STATE);
    notify(&b, 0x10080);
    assert(battery.emitted == 9 && refreshes == before + 11);

    now_ticks += interval;
    notify(&b, NOTIF_BAT_STATUS);
    assert(battery.emitted == 10);
    notify(&b, NOTIF_BAT_STATUS);
    assert(qcom_battmgr_suspend(&dev) == 0);
    assert(qcom_battmgr_resume(&dev) == 0);
    run_due_work(&b, now_ticks);
    assert(battery.emitted == 11 && refreshes == before + 12);

    now_ticks += interval;
    notify(&b, NOTIF_BAT_STATUS);
    assert(battery.emitted == 12);
    qcom_battmgr_pdr_notify(&b, 0);
    qcom_battmgr_pdr_notify(&b, SERVREG_SERVICE_STATE_UP);
    notify(&b, NOTIF_BAT_STATUS);
    assert(battery.emitted == 13 && refreshes == before + 13);
}

static void test_replacement(void)
{
    struct qcom_battmgr b = { .variant = QCOM_BATTMGR_UKE };
    struct qcom_battmgr_uke_transaction *tx = &b.transaction;
    unsigned long flags;

    tx->request_session = (struct pmic_glink_session){ 4, 7 };
    tx->desynced = true;
    for (unsigned i = 0; i < 4; ++i) {
        b.client = (struct pmic_glink_session){ 4 + (i & 1), 7 + (i >> 1) };
        qcom_battmgr_pdr_notify(&b, SERVREG_SERVICE_STATE_UP);
        spin_lock_irqsave(&tx->lock, flags);
        assert(qcom_battmgr_uke_replacement_session(&b) == (i == 3));
        spin_unlock_irqrestore(&tx->lock, flags);
        qcom_battmgr_pdr_notify(&b, 0);
    }
    assert(tx->firmware_generation == 8);
}

int main(void)
{
    test_lifecycle();
    test_repeated_status();
    test_direct_refresh();
    test_replacement();
    puts("Battery events: immediate first, bounded trailing, exact event bypass, resume, PDR and removal passed.");
}
