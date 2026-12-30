/*
 * SPDX-License-Identifier: MIT
 *
 * Lets the left half alone take the place of the right half for the computer. See identity.h.
 *
 * Pairings belong to the right half. A computer paired here, or a pairing cleared here, would not
 * match it any more, so both are blocked. CMakeLists.txt wraps the functions below with the linker.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/init.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/crc.h>

#include <zmk/ble.h>

#include "identity.h"

#define TAKEN_OVER "goblit/identity"

static struct {
    struct identity_header header;
    uint8_t records[IDENTITY_MAX];
} __aligned(4) kept;

static int read_crc(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                    void *crc) {
    if (len == sizeof(uint32_t)) {
        read_cb(cb_arg, crc, len);
    }
    return 0;
}

static int find_old(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                    void *found) {
    char *old = found;

    if (!old[0] && (strncmp(name, "bt/", 3) == 0 || strncmp(name, "ble/", 4) == 0)) {
        strncpy(old, name, SETTINGS_MAX_NAME_LEN);
    }
    return 0;
}

static bool load_kept(void) {
    const struct flash_area *area;

    if (flash_area_open(FIXED_PARTITION_ID(identity_partition), &area) != 0) {
        return false;
    }
    int err = flash_area_read(area, 0, &kept, sizeof(kept));
    flash_area_close(area);

    return err == 0 && kept.header.magic == IDENTITY_MAGIC && kept.header.size <= IDENTITY_MAX &&
           crc32_ieee(kept.records, kept.header.size) == kept.header.crc;
}

/* Runs before Bluetooth starts and before the settings are loaded. */
static int take_over(void) {
    uint32_t current = 0;

    if (settings_subsys_init() != 0 || !load_kept()) {
        return 0;
    }
    settings_load_subtree_direct(TAKEN_OVER, read_crc, &current);
    if (current == kept.header.crc) {
        return 0;
    }

    while (true) {
        char old[SETTINGS_MAX_NAME_LEN + 1] = {0};

        settings_load_subtree_direct(NULL, find_old, old);
        if (!old[0] || settings_delete(old) != 0) {
            break;
        }
    }

    for (size_t at = 0; at + 2 <= kept.header.size;) {
        char name[SETTINGS_MAX_NAME_LEN + 1] = {0};
        size_t name_len = kept.records[at];
        size_t len = kept.records[at + 1];

        at += 2;
        if (name_len > SETTINGS_MAX_NAME_LEN || at + name_len + len > kept.header.size) {
            return 0;
        }
        memcpy(name, &kept.records[at], name_len);
        if (settings_save_one(name, &kept.records[at + name_len], len) != 0) {
            return 0;
        }
        at += name_len + len;
    }
    /* Last, so that an interrupted takeover starts again. */
    settings_save_one(TAKEN_OVER, &kept.header.crc, sizeof(kept.header.crc));
    return 0;
}

SYS_INIT(take_over, APPLICATION, 45);
BUILD_ASSERT(CONFIG_ZMK_BLE_INIT_PRIORITY > 45);

int __real_bt_le_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad,
                           size_t ad_len, const struct bt_data *sd, size_t sd_len);
int __wrap_bt_le_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad,
                           size_t ad_len, const struct bt_data *sd, size_t sd_len) {
    /* Must be an error: on success ble.c would record that it is advertising. */
    return zmk_ble_active_profile_is_open() || alone_is_leaving()
               ? -ECANCELED
               : __real_bt_le_adv_start(param, ad, ad_len, sd, sd_len);
}

void __wrap_zmk_ble_clear_bonds(void) {}
void __wrap_zmk_ble_clear_all_bonds(void) {}
