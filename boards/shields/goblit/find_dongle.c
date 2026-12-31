/*
 * SPDX-License-Identifier: MIT
 *
 * The right half without the dongle: listens for the dongle and starts the other firmware
 * (with_dongle.c) when it hears it. See pairings.h.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/reboot.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>

#include "identity.h"
#include "pairings.h"
#include "second_firmware.h"

#define OTHER_START FIXED_PARTITION_OFFSET(with_dongle_partition)
#define OTHER_SIZE FIXED_PARTITION_SIZE(with_dongle_partition)

/* Do not interrupt typing. */
#define QUIET_MS 500
/* For the computer to hear that this half leaves. Otherwise it waits for the lost connection. */
#define GOODBYE K_MSEC(300)
/* After a start, look for the dongle before calling the computer. Otherwise the computer connects
 * for a moment each time.
 */
#define LOOK_FIRST K_MSEC(300)
/* After the dongle was heard but did not connect. */
#define IGNORE K_MINUTES(2)
/* A dongle that is almost out of reach is worse than none. */
#define WEAKEST_DBM -85

/* 5 ms in every 100 ms, in units of 0.625 ms. The dongle calls every 30 to 50 ms, so this hears it
 * after about 1 s. Nothing is sent while listening, so longer turns make the trackball stutter.
 */
#define TURN 8
#define LISTEN BT_LE_SCAN_PARAM(BT_LE_SCAN_TYPE_PASSIVE, BT_LE_SCAN_OPT_NONE, 160, TURN)
/* While ZMK looks for the left half: 5 ms in every 20 ms, instead of 30 ms in every 60 ms. */
#define SEARCH_INTERVAL 32
#define CHECK_EVERY K_SECONDS(2)

static bool looking_first = true;
static bool leaving;
static bool ignoring;
static bool listening;
static int keys_down;
static int64_t last_key = -QUIET_MS;
static uint8_t note;

/* Runs before anything is set up, so the other firmware finds the chip as after a reset. */
static int start_other(void) {
    note = NOTE;
    NOTE = 0;
    if ((note == NOTE_HEARD || note == NOTE_KEPT) &&
        second_firmware_present(OTHER_START, OTHER_SIZE)) {
        NOTE = note | NOTE_STARTED;
        second_firmware_start(OTHER_START);
    }
    return 0;
}

SYS_INIT(start_other, EARLY, 0);

static void restart(struct k_work *work) {
    NOTE = NOTE_HEARD;
    NRF_POWER->GPREGRET = SKIP_BOOTLOADER;
    sys_reboot(SYS_REBOOT_WARM);
}

static K_WORK_DELAYABLE_DEFINE(restart_work, restart);

static void disconnect(struct bt_conn *conn, void *any) {
    if (bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN) == 0) {
        *(bool *)any = true;
    }
}

static void leave(struct k_work *work) {
    int64_t wait = last_key + QUIET_MS - k_uptime_get();
    bool any = false;

    if (keys_down > 0 || wait > 0) {
        k_work_reschedule(k_work_delayable_from_work(work), K_MSEC(MAX(wait, 100)));
        return;
    }
    leaving = true;
    bt_le_scan_stop();
    bt_le_adv_stop();
    bt_conn_foreach(BT_CONN_TYPE_LE, disconnect, &any);
    k_work_reschedule(&restart_work, any ? GOODBYE : K_NO_WAIT);
}

static K_WORK_DELAYABLE_DEFINE(leave_work, leave);

static bool find_mark(struct bt_data *data, void *found) {
    static const uint8_t mark[] = {DONGLE_MARK};

    if (data->type == BT_DATA_MANUFACTURER_DATA && data->data_len == sizeof(mark) &&
        memcmp(data->data, mark, sizeof(mark)) == 0) {
        *(bool *)found = true;
        return false;
    }
    return true;
}

static void heard(const struct bt_le_scan_recv_info *info, struct net_buf_simple *data) {
    bool found = false;

    if (leaving || ignoring || info->rssi < WEAKEST_DBM) {
        return;
    }
    bt_data_parse(data, find_mark, &found);
    if (found && second_firmware_present(OTHER_START, OTHER_SIZE)) {
        k_work_schedule(&leave_work, K_NO_WAIT);
    }
}

static struct bt_le_scan_cb scan_callbacks = {.recv = heard};

int __real_bt_le_scan_start(const struct bt_le_scan_param *param, bt_le_scan_cb_t *callback);
/* There is one scanner, and ZMK's search for the left half comes first. It hears the dongle too. */
int __wrap_bt_le_scan_start(const struct bt_le_scan_param *param, bt_le_scan_cb_t *callback) {
    struct bt_le_scan_param all = *param;

    /* Otherwise a dongle that is too weak or ignored at first is never reported again. */
    all.options &= ~BT_LE_SCAN_OPT_FILTER_DUPLICATE;
    all.interval = SEARCH_INTERVAL;
    all.window = TURN;
    if (listening) {
        listening = false;
        bt_le_scan_stop();
    }
    return __real_bt_le_scan_start(&all, callback);
}

static void check(struct k_work *work) {
    if (!leaving && !listening && left_half_connected()) {
        /* Before the call, because the function above can run in between. */
        listening = true;
        if (__real_bt_le_scan_start(LISTEN, NULL) != 0) {
            listening = false;
        }
    }
    k_work_reschedule(k_work_delayable_from_work(work), CHECK_EVERY);
}

static K_WORK_DELAYABLE_DEFINE(check_work, check);

static void stop_ignoring(struct k_work *work) { ignoring = false; }

static K_WORK_DELAYABLE_DEFINE(stop_ignoring_work, stop_ignoring);

int update_advertising(void); /* ble.c */

static void call_computer(struct k_work *work) {
    looking_first = false;
    if (!leaving) {
        update_advertising();
    }
}

static K_WORK_DELAYABLE_DEFINE(call_computer_work, call_computer);

bool right_half_is_busy(void) {
    if (looking_first) {
        /* Counts from the first question, when Bluetooth is ready. */
        k_work_schedule(&call_computer_work, LOOK_FIRST);
    }
    return looking_first || leaving;
}

static int listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *key = as_zmk_position_state_changed(eh);

    if (key) {
        keys_down = MAX(keys_down + (key->state ? 1 : -1), 0);
        last_key = k_uptime_get();
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(goblit_find_dongle, listener);
ZMK_SUBSCRIPTION(goblit_find_dongle, zmk_position_state_changed);

static int start(void) {
    bt_le_scan_cb_register(&scan_callbacks);
    if (note == NOTE_NOT_FOUND) {
        ignoring = true;
        looking_first = false;
        k_work_reschedule(&stop_ignoring_work, IGNORE);
    }
    k_work_reschedule(&check_work, CHECK_EVERY);
    return 0;
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
