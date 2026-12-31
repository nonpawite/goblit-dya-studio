/*
 * SPDX-License-Identifier: MIT
 *
 * Sends the pairings with the computers to the left half. See identity.h. Also runs on the dongle,
 * which takes the place of the right half.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/crc.h>

#include <zmk/ble.h>
#include <zmk/event_manager.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/split/central.h>

#include "identity.h"

/* Pairing and connecting write several settings. Wait until they are all there. */
#define SETTLE K_SECONDS(5)
/* One part can take 7 of the 10 send buffers, and a full queue drops data. The left half may listen
 * only every 225 ms, so give the queue time to empty.
 */
#define BETWEEN_PARTS K_MSEC(500)
#define RETRY K_SECONDS(5)

static uint8_t records[IDENTITY_MAX];
static size_t size;
static uint32_t crc;
static size_t sent;
/* What the left half has. */
static uint32_t confirmed;
static bool overflow;

static void add(const char *name, const void *value, size_t len) {
    size_t name_len = strlen(name);

    if (len > UINT8_MAX || size + 2 + name_len + len > sizeof(records)) {
        overflow = true;
        return;
    }
    records[size++] = name_len;
    records[size++] = len;
    memcpy(&records[size], name, name_len);
    size += name_len;
    memcpy(&records[size], value, len);
    size += len;
}

/* Settings of one computer end with its address, e.g. bt/keys/a1b2c3d4e5f61. */
static bool is_computer(const char *address) {
    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        const bt_addr_le_t *peer = zmk_ble_profile_address(i);
        char text[16];

        snprintf(text, sizeof(text), "%02x%02x%02x%02x%02x%02x%u", peer->a.val[5], peer->a.val[4],
                 peer->a.val[3], peer->a.val[2], peer->a.val[1], peer->a.val[0], peer->type);
        if (!zmk_ble_profile_is_open(i) && strcmp(address, text) == 0) {
            return true;
        }
    }
    return false;
}

static bool wanted(const char *name) {
    static const char *const per_computer[] = {"bt/keys/", "bt/ccc/", "bt/cf/", "bt/sc/"};

    for (int i = 0; i < ARRAY_SIZE(per_computer); i++) {
        size_t len = strlen(per_computer[i]);

        if (strncmp(name, per_computer[i], len) == 0) {
            return is_computer(name + len);
        }
    }
    return strcmp(name, "bt/hash") == 0 || strcmp(name, "goblit/windows") == 0 ||
           strncmp(name, "ble/profiles/", strlen("ble/profiles/")) == 0;
}

static int collect_one(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                       void *param) {
    uint8_t value[UINT8_MAX];

    if (!wanted(name)) {
        return 0;
    }
    if (len > sizeof(value)) {
        overflow = true;
        return 0;
    }

    ssize_t got = read_cb(cb_arg, value, len);
    if (got > 0) {
        add(name, value, got);
    }
    return 0;
}

static void send(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(send_work, send);

/* The left half alone can not pair, so it has nothing to do in an empty slot. */
static uint8_t paired_slot(void) {
    uint8_t active = zmk_ble_active_profile_index();

    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        uint8_t slot = (active + i) % ZMK_BLE_PROFILE_COUNT;

        if (!zmk_ble_profile_is_open(slot)) {
            return slot;
        }
    }
    return active;
}

static void collect(struct k_work *work) {
    static bool started;

    /* Do not start in an empty slot when a computer is paired in another one. */
    if (!started) {
        started = true;
        zmk_ble_prof_select(paired_slot());
    }

    /* A name saved by earlier firmware would win over the configured one. */
    if (strcmp(bt_get_name(), CONFIG_BT_DEVICE_NAME) != 0) {
        zmk_ble_set_device_name(CONFIG_BT_DEVICE_NAME);
    }

    k_work_cancel_delayable(&send_work);
    size = 0;
    overflow = false;

    bt_addr_le_t address[CONFIG_BT_ID_MAX];
    size_t count = ARRAY_SIZE(address);
    uint8_t slot = paired_slot();

    bt_id_get(address, &count);
    add("bt/id", &address[BT_ID_DEFAULT], sizeof(address[0]));
    add("ble/active_profile", &slot, sizeof(slot));
    settings_load_subtree_direct(NULL, collect_one, NULL);
    if (overflow) {
        return;
    }

    crc = crc32_ieee(records, size);
    sent = 0;
    if (crc != confirmed) {
        k_work_reschedule(&send_work, K_NO_WAIT);
    }
}

static K_WORK_DELAYABLE_DEFINE(collect_work, collect);

#if IS_ENABLED(CONFIG_SHIELD_GOBLIT_AUTO_DONGLE)
static int read_address(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                        void *address) {
    if (len == sizeof(bt_addr_le_t)) {
        read_cb(cb_arg, address, len);
    }
    return 0;
}

/* The right half is connected as well. The left half comes first in the set (pairings.c). */
static bool is_left(const struct bt_conn_info *info) {
    static bt_addr_le_t left;

    if (bt_addr_le_eq(&left, BT_ADDR_LE_ANY)) {
        settings_load_subtree_direct("ble/peripheral_addresses/0", read_address, &left);
    }
    return bt_addr_le_eq(info->le.dst, &left);
}
#else
static bool is_left(const struct bt_conn_info *info) { return true; }
#endif

static void find_left(struct bt_conn *conn, void *found) {
    struct bt_conn_info info;

    if (bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_CENTRAL &&
        info.state == BT_CONN_STATE_CONNECTED && is_left(&info)) {
        *(bool *)found = true;
    }
}

bool left_half_connected(void) {
    bool left = false;

    bt_conn_foreach(BT_CONN_TYPE_LE, find_left, &left);
    return left;
}

static void send(struct k_work *work) {
    if (crc == confirmed) {
        return;
    }
    if (!left_half_connected() || sent >= size) {
        sent = 0;
        k_work_reschedule(&send_work, RETRY);
        return;
    }

    struct zmk_split_relay_event_payload payload = {
        .header = {.event_data_size = sizeof(struct identity_part),
                   .event_type_size = strlen(IDENTITY_EVENT)},
        .event_type = IDENTITY_EVENT,
    };
    struct identity_part part = {.crc = crc, .size = size, .offset = sent};
    size_t len = MIN(size - sent, IDENTITY_PART);

    memcpy(part.data, &records[sent], len);
    memcpy(payload.event_data, &part, sizeof(part));
    zmk_split_central_send_relay_event(&payload);
    sent += len;
    k_work_reschedule(&send_work, BETWEEN_PARTS);
}

static int listener(const zmk_event_t *eh) {
    const struct zmk_relay_event_received *relay = as_zmk_relay_event_received(eh);

    if (!relay) {
        k_work_reschedule(&collect_work, SETTLE);
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (strcmp(relay->event_name, IDENTITY_EVENT) == 0 &&
        relay->event_data_size == sizeof(confirmed)) {
        memcpy(&confirmed, relay->event_data, sizeof(confirmed));
        return ZMK_EV_EVENT_HANDLED;
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(goblit_identity, listener);
ZMK_SUBSCRIPTION(goblit_identity, zmk_ble_active_profile_changed);
ZMK_SUBSCRIPTION(goblit_identity, zmk_relay_event_received);

static int start(void) {
    k_work_reschedule(&collect_work, SETTLE);
    return 0;
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
