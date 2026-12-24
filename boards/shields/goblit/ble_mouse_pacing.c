/*
 * SPDX-License-Identifier: MIT
 *
 * Keeps the Bluetooth pointer from trailing behind the trackball. Stock ZMK queues every mouse
 * report in order, so when the host takes fewer reports than the trackball makes, old movement
 * piles up. Here at most two reports are on their way; newer movement is summed until one of them
 * is delivered. No movement is dropped, and button changes keep their order.
 *
 * CMakeLists.txt wraps the two functions below with the linker (--wrap).
 */

#include <zephyr/bluetooth/gatt.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <zmk/hid.h>

/* One being sent and one ready for the next connection event. */
#define MAX_IN_FLIGHT 2
/* Only reports with different buttons take separate slots. */
#define MAX_WAITING 8
/* A report not confirmed after this long was lost with its connection. */
#define STALL_MS 200

static struct zmk_hid_mouse_report_body waiting[MAX_WAITING];
static int waiting_count;
static int in_flight;
static int64_t last_sent;
static struct k_spinlock lock;

static void stalled(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(stall_work, stalled);

int __real_zmk_hog_send_mouse_report(struct zmk_hid_mouse_report_body *report);
int __real_bt_gatt_notify_cb(struct bt_conn *conn, struct bt_gatt_notify_params *params);

static int16_t add(int16_t a, int16_t b) { return CLAMP(a + b, INT16_MIN, INT16_MAX); }

static int send_waiting(void) {
    int err = 0;

    while (true) {
        struct zmk_hid_mouse_report_body next;
        k_spinlock_key_t key = k_spin_lock(&lock);
        bool send = waiting_count > 0 && in_flight < MAX_IN_FLIGHT;
        bool blocked = waiting_count > 0 && !send;

        if (send) {
            next = waiting[0];
            waiting_count--;
            memmove(&waiting[0], &waiting[1], waiting_count * sizeof(waiting[0]));
            in_flight++;
            last_sent = k_uptime_get();
        }
        k_spin_unlock(&lock, key);

        if (blocked) {
            k_work_schedule(&stall_work, K_MSEC(STALL_MS));
        }
        if (!send) {
            return err;
        }
        err = __real_zmk_hog_send_mouse_report(&next);
    }
}

static void stalled(struct k_work *work) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    in_flight = 0;
    k_spin_unlock(&lock, key);
    send_waiting();
}

static void one_done(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    in_flight = MAX(in_flight - 1, 0);
    k_spin_unlock(&lock, key);
}

static void delivered(struct bt_conn *conn, void *user_data) {
    one_done();
    k_work_cancel_delayable(&stall_work);
    send_waiting();
}

int __wrap_zmk_hog_send_mouse_report(struct zmk_hid_mouse_report_body *report) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    struct zmk_hid_mouse_report_body *last = waiting_count ? &waiting[waiting_count - 1] : NULL;

    if (k_uptime_get() - last_sent > STALL_MS) {
        in_flight = 0;
    }

    if (last && (last->buttons == report->buttons || waiting_count == MAX_WAITING)) {
        last->buttons = report->buttons;
        last->d_x = add(last->d_x, report->d_x);
        last->d_y = add(last->d_y, report->d_y);
        last->d_scroll_x = add(last->d_scroll_x, report->d_scroll_x);
        last->d_scroll_y = add(last->d_scroll_y, report->d_scroll_y);
    } else {
        waiting[waiting_count++] = *report;
    }
    k_spin_unlock(&lock, key);

    return send_waiting();
}

int __wrap_bt_gatt_notify_cb(struct bt_conn *conn, struct bt_gatt_notify_params *params) {
    /* Mouse reports are the only ones of this size sent without a callback. */
    bool mouse = params->func == NULL && params->len == sizeof(struct zmk_hid_mouse_report_body);

    if (mouse) {
        params->func = delivered;
    }

    int err = __real_bt_gatt_notify_cb(conn, params);

    if (mouse && err) {
        one_done();
    }
    return err;
}
