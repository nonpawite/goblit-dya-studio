/*
 * SPDX-License-Identifier: MIT
 *
 * Turns the pairings of this part into a numbered set, and a newer set into the pairings of this
 * part. Runs on the two parts that talk to the computer: the right half without the dongle, and the
 * dongle. See pairings.h.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/crc.h>

#include <zmk/ble.h>
#include <zmk/event_manager.h>
#include <zmk/events/ble_active_profile_changed.h>

#include "pairings.h"

/* Pairing writes several settings. Wait until they are all there. */
#define SETTLE K_SECONDS(5)
/* Which set the pairings of this part came from: version and crc. */
#define APPLIED "goblit/pairings"
/* Bit 0 is the profile of the USB connection. That one is not the same computer on every part. */
#define WINDOWS "goblit/windows"
#define WINDOWS_USB BIT(0)
#define LEFT_HALF "ble/peripheral_addresses/0"
#define RECORDS 48

static struct pairings collected;

static bool starts_with(const char *name, const char *start) {
    return strncmp(name, start, strlen(start)) == 0;
}

struct reading {
    void *value;
    size_t len;
    bool found;
};

static int read_one(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                    void *param) {
    struct reading *reading = param;

    if (len == reading->len) {
        reading->found = read_cb(cb_arg, reading->value, len) == len;
    }
    return 0;
}

static bool read_setting(const char *name, void *value, size_t len) {
    struct reading reading = {.value = value, .len = len};

    settings_load_subtree_direct(name, read_one, &reading);
    return reading.found;
}

/* Settings of one device end with its address, e.g. bt/keys/a1b2c3d4e5f61. */
static const char *device_of(const char *name) {
    static const char *const per_device[] = {"bt/keys/", "bt/ccc/", "bt/cf/"};

    for (int i = 0; i < ARRAY_SIZE(per_device); i++) {
        if (starts_with(name, per_device[i])) {
            return name + strlen(per_device[i]);
        }
    }
    return NULL;
}

static bool same_device(const char *text, const bt_addr_le_t *address) {
    char own[16];

    snprintf(own, sizeof(own), "%02x%02x%02x%02x%02x%02x%u", address->a.val[5], address->a.val[4],
             address->a.val[3], address->a.val[2], address->a.val[1], address->a.val[0],
             address->type);
    return strcmp(text, own) == 0;
}

/* ---- From a set to the pairings of this part, before Bluetooth starts ---- */

static bt_addr_le_t halves[CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS];

struct search {
    bool everything;
    char name[SETTINGS_MAX_NAME_LEN + 1];
};

static int find_outdated(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                         void *param) {
    struct search *search = param;
    const char *device = device_of(name);
    bool outdated = starts_with(name, "ble/profiles/") || device;

    if (search->everything) {
        outdated = starts_with(name, "bt/") || starts_with(name, "ble/");
    } else if (device) {
        for (int i = 0; i < ARRAY_SIZE(halves); i++) {
            outdated = outdated && !same_device(device, &halves[i]);
        }
    }
    if (outdated && !search->name[0]) {
        strncpy(search->name, name, SETTINGS_MAX_NAME_LEN);
    }
    return 0;
}

static void delete_outdated(bool everything) {
    while (true) {
        struct search search = {.everything = everything};

        settings_load_subtree_direct(NULL, find_outdated, &search);
        if (!search.name[0] || settings_delete(search.name) != 0) {
            return;
        }
    }
}

static int apply(void) {
    uint32_t applied[2] = {0};
    bt_addr_le_t own = {0};
    bt_addr_le_t shared;

    if (settings_subsys_init() != 0) {
        return 0;
    }
    pairings_load();
    if (!pairings_address(&shared)) {
        /* A dongle that has not met the right half yet starts from nothing. */
        if (IS_ENABLED(CONFIG_SHIELD_GOBLIT_AUTO_DONGLE)) {
            delete_outdated(true);
        }
        return 0;
    }
    read_setting(APPLIED, applied, sizeof(applied));
    if (applied[0] == pairings.version && applied[1] == pairings.crc) {
        return 0;
    }

    for (int i = 0; i < ARRAY_SIZE(halves); i++) {
        char name[32];

        snprintf(name, sizeof(name), "ble/peripheral_addresses/%d", i);
        read_setting(name, &halves[i], sizeof(halves[i]));
    }
    read_setting("bt/id", &own, sizeof(own));
    delete_outdated(!bt_addr_le_eq(&own, &shared));

    for (size_t at = 0; at + 2 <= pairings.size;) {
        char name[SETTINGS_MAX_NAME_LEN + 1] = {0};
        size_t name_len = pairings.records[at];
        size_t len = pairings.records[at + 1];
        const uint8_t *value = &pairings.records[at + 2 + name_len];
        uint32_t windows;

        at += 2 + name_len + len;
        if (name_len > SETTINGS_MAX_NAME_LEN || at > pairings.size) {
            return 0;
        }
        memcpy(name, value - name_len, name_len);
        if (strcmp(name, WINDOWS) == 0 && len == sizeof(windows)) {
            uint32_t own_windows = 0;

            read_setting(WINDOWS, &own_windows, sizeof(own_windows));
            memcpy(&windows, value, len);
            windows |= own_windows & WINDOWS_USB;
            value = (const uint8_t *)&windows;
        }
        if (settings_save_one(name, value, len) != 0) {
            return 0;
        }
    }
    /* Last, so that an interrupted change starts again. */
    applied[0] = pairings.version;
    applied[1] = pairings.crc;
    settings_save_one(APPLIED, applied, sizeof(applied));
    return 0;
}

SYS_INIT(apply, APPLICATION, 45);
BUILD_ASSERT(CONFIG_ZMK_BLE_INIT_PRIORITY > 45);

/* ---- From the pairings of this part to a set ---- */

static struct {
    uint8_t bytes[PAIRINGS_MAX];
    size_t size;
    uint16_t at[RECORDS];
    int count;
    bool overflow;
} found;

static void add(const char *name, const void *value, size_t len) {
    size_t name_len = strlen(name);

    if (len > UINT8_MAX || found.count == RECORDS ||
        found.size + 2 + name_len + len > sizeof(found.bytes)) {
        found.overflow = true;
        return;
    }
    found.at[found.count++] = found.size;
    found.bytes[found.size++] = name_len;
    found.bytes[found.size++] = len;
    memcpy(&found.bytes[found.size], name, name_len);
    memcpy(&found.bytes[found.size + name_len], value, len);
    found.size += name_len + len;
}

static bool wanted(const char *name) {
    const char *device = device_of(name);

    if (device) {
        /* The left half has to find its own pairing on the dongle, but only the key. */
        if (same_device(device, &halves[0])) {
            return starts_with(name, "bt/keys/");
        }
        for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
            if (!zmk_ble_profile_is_open(i) && same_device(device, zmk_ble_profile_address(i))) {
                return true;
            }
        }
        return false;
    }
    return starts_with(name, "ble/profiles/") || strcmp(name, LEFT_HALF) == 0;
}

static int collect_one(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                       void *param) {
    uint8_t value[UINT8_MAX];

    if (!wanted(name)) {
        return 0;
    }
    if (len > sizeof(value)) {
        found.overflow = true;
        return 0;
    }

    ssize_t got = read_cb(cb_arg, value, len);
    if (got > 0) {
        add(name, value, got);
    }
    return 0;
}

static int by_name(const void *a, const void *b) {
    const uint8_t *first = &found.bytes[*(const uint16_t *)a];
    const uint8_t *second = &found.bytes[*(const uint16_t *)b];
    int order = memcmp(first + 2, second + 2, MIN(first[0], second[0]));

    return order ? order : first[0] - second[0];
}

/* The crc of everything that makes a new set. What a computer subscribed to (ccc) and supports (cf)
 * goes along, but changes at odd times and does not matter enough to restart the dongle for.
 */
static uint32_t essence(const struct pairings *set) {
    uint32_t crc = 0;

    for (size_t at = 0; at + 2 <= set->size;) {
        const char *name = (const char *)&set->records[at + 2];
        size_t len = 2 + set->records[at] + set->records[at + 1];

        if (!starts_with(name, "bt/ccc/") && !starts_with(name, "bt/cf/")) {
            crc = crc32_ieee_update(crc, &set->records[at], len);
        }
        at += len;
    }
    return crc;
}

static void collect(struct k_work *work) {
    bt_addr_le_t address[CONFIG_BT_ID_MAX];
    size_t count = ARRAY_SIZE(address);
    uint32_t windows = 0;

    /* The dongle has no pairings worth sharing before it met the right half. */
    if (IS_ENABLED(CONFIG_SHIELD_GOBLIT_AUTO_DONGLE) && pairings.version == 0) {
        return;
    }

    memset(&found, 0, sizeof(found));
    read_setting(LEFT_HALF, &halves[0], sizeof(halves[0]));
    read_setting(WINDOWS, &windows, sizeof(windows));
    windows &= ~WINDOWS_USB;
    bt_id_get(address, &count);
    add("bt/id", &address[BT_ID_DEFAULT], sizeof(address[0]));
    add(WINDOWS, &windows, sizeof(windows));
    settings_load_subtree_direct(NULL, collect_one, NULL);
    if (found.overflow) {
        return;
    }

    qsort(found.at, found.count, sizeof(found.at[0]), by_name);
    memset(&collected, 0, sizeof(collected));
    for (int i = 0; i < found.count; i++) {
        const uint8_t *record = &found.bytes[found.at[i]];
        size_t len = 2 + record[0] + record[1];

        memcpy(&collected.records[collected.size], record, len);
        collected.size += len;
    }
    if (pairings.version > 0 && essence(&collected) == essence(&pairings)) {
        return;
    }

    collected.magic = PAIRINGS_MAGIC;
    collected.version = pairings.version + 1;
    collected.crc = crc32_ieee(collected.records, collected.size);
    if (pairings_store(&collected) == 0) {
        uint32_t applied[2] = {pairings.version, pairings.crc};

        settings_save_one(APPLIED, applied, sizeof(applied));
        if (IS_ENABLED(CONFIG_SHIELD_GOBLIT_AUTO_DONGLE)) {
            pairings_changed();
        }
    }
}

static K_WORK_DELAYABLE_DEFINE(collect_work, collect);

static int listener(const zmk_event_t *eh) {
    k_work_reschedule(&collect_work, SETTLE);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(goblit_pairings, listener);
ZMK_SUBSCRIPTION(goblit_pairings, zmk_ble_active_profile_changed);

static int start(void) {
    k_work_reschedule(&collect_work, SETTLE);
    return 0;
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
