/*
 * SPDX-License-Identifier: MIT
 *
 * Asks the computer for a faster connection, but only if it chose a slow one. Zephyr's own request
 * (BT_GAP_AUTO_UPDATE_CONN_PARAMS) goes out 5 s after every connection, also when the connection is
 * fast already. macOS then changes it twice, and nothing arrives for 0.6 s.
 */

#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>

/* Computers set the connection up during the first seconds. */
#define SETTLE K_SECONDS(6)

static void check(struct bt_conn *conn, void *data) {
    struct bt_conn_info info;

    if (bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_PERIPHERAL &&
        info.state == BT_CONN_STATE_CONNECTED &&
        info.le.interval > CONFIG_BT_PERIPHERAL_PREF_MAX_INT) {
        bt_conn_le_param_update(conn, BT_LE_CONN_PARAM(CONFIG_BT_PERIPHERAL_PREF_MIN_INT,
                                                       CONFIG_BT_PERIPHERAL_PREF_MAX_INT,
                                                       CONFIG_BT_PERIPHERAL_PREF_LATENCY,
                                                       CONFIG_BT_PERIPHERAL_PREF_TIMEOUT));
    }
}

static void check_all(struct k_work *work) { bt_conn_foreach(BT_CONN_TYPE_LE, check, NULL); }

static K_WORK_DELAYABLE_DEFINE(check_work, check_all);

static void connected(struct bt_conn *conn, uint8_t err) {
    if (!err) {
        k_work_reschedule(&check_work, SETTLE);
    }
}

BT_CONN_CB_DEFINE(faster_link_callbacks) = {.connected = connected};
