/*
 * SPDX-License-Identifier: MIT
 *
 * Ends working alone when the right half is back: both halves use the same address, so hearing it
 * from someone else means the right half is on. A restart leads to the first firmware (left_mode.c),
 * which connects to the right half.
 */

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/reboot.h>

#include <soc.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>

#include "identity.h"

/* Do not interrupt typing. */
#define QUIET_MS 500
/* For the computer to hear that this half leaves. Otherwise it waits for the lost connection. */
#define GOODBYE K_MSEC(300)

/* 170 ms in every 1.28 s, in units of 0.625 ms. Listening all the time would drain the battery. The
 * right half waiting for a computer sends at least every 160 ms, so every turn hears it.
 */
#define LISTEN BT_LE_SCAN_PARAM(BT_LE_SCAN_TYPE_PASSIVE, BT_LE_SCAN_OPT_FILTER_DUPLICATE, 2048, 272)

static bool leaving;
static int keys_down;
static int64_t last_key;

bool alone_is_leaving(void) { return leaving; }

static void restart(struct k_work *work) {
    NRF_POWER->GPREGRET = SKIP_BOOTLOADER;
    sys_reboot(SYS_REBOOT_WARM);
}

static K_WORK_DELAYABLE_DEFINE(restart_work, restart);

static void disconnect(struct bt_conn *conn, void *data) {
    bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static void leave(struct k_work *work) {
    int64_t wait = last_key + QUIET_MS - k_uptime_get();

    if (keys_down > 0 || wait > 0) {
        k_work_reschedule(k_work_delayable_from_work(work), K_MSEC(MAX(wait, 100)));
        return;
    }
    leaving = true;
    bt_le_scan_stop();
    bt_le_adv_stop();
    bt_conn_foreach(BT_CONN_TYPE_LE, disconnect, NULL);
    k_work_reschedule(&restart_work, GOODBYE);
}

static K_WORK_DELAYABLE_DEFINE(leave_work, leave);

static void heard(const bt_addr_le_t *address, int8_t rssi, uint8_t type,
                  struct net_buf_simple *data) {
    bt_addr_le_t own[CONFIG_BT_ID_MAX];
    size_t count = ARRAY_SIZE(own);

    bt_id_get(own, &count);
    if (count > 0 && bt_addr_le_eq(address, &own[BT_ID_DEFAULT])) {
        k_work_schedule(&leave_work, K_NO_WAIT);
    }
}

static void listen(struct k_work *work) {
    if (bt_le_scan_start(LISTEN, heard) != 0) {
        k_work_reschedule(k_work_delayable_from_work(work), K_SECONDS(1));
    }
}

static K_WORK_DELAYABLE_DEFINE(listen_work, listen);

static int listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *key = as_zmk_position_state_changed(eh);

    if (key) {
        keys_down = MAX(keys_down + (key->state ? 1 : -1), 0);
        last_key = k_uptime_get();
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(goblit_rejoin, listener);
ZMK_SUBSCRIPTION(goblit_rejoin, zmk_position_state_changed);

static int start(void) {
    k_work_reschedule(&listen_work, K_SECONDS(1));
    return 0;
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
