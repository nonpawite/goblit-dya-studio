/*
 * SPDX-License-Identifier: MIT
 *
 * The dongle calls the halves when they work without it. All its advertising carries a mark that the
 * right half listens for (find_dongle.c). The left half alone listens for the address (rejoin_alone.c).
 * See pairings.h.
 *
 * Also copies the settings of the normal dongle firmware once, so that DYA Studio changes stay and
 * the normal firmware finds its own settings unchanged when it is flashed again.
 */

#include <errno.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>

#include "pairings.h"

#define CHECK_EVERY K_MSEC(500)

/* The right half listens only 60 ms at a time. */
#define INTERVAL_MIN BT_GAP_MS_TO_ADV_INTERVAL(30)
#define INTERVAL_MAX BT_GAP_MS_TO_ADV_INTERVAL(50)

#define CALL BT_LE_ADV_PARAM(BT_LE_ADV_OPT_USE_IDENTITY, INTERVAL_MIN, INTERVAL_MAX, NULL)

static const struct bt_data mark = BT_DATA_BYTES(BT_DATA_MANUFACTURER_DATA, DONGLE_MARK);
static bool calling;

int __real_bt_le_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad,
                           size_t ad_len, const struct bt_data *sd, size_t sd_len);

int dongle_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad, size_t ad_len,
                     const struct bt_data *sd, size_t sd_len) {
    struct bt_le_adv_param faster = *param;
    struct bt_data marked[8];

    /* Before the dongle has the shared address, the computer would see a second keyboard. */
    if (pairings.version == 0 || ad_len >= ARRAY_SIZE(marked)) {
        return -ECANCELED;
    }
    for (size_t i = 0; i < ad_len; i++) {
        marked[i] = ad[i];
    }
    marked[ad_len] = mark;
    faster.interval_min = INTERVAL_MIN;
    faster.interval_max = INTERVAL_MAX;

    /* There is one advertiser, and the computer comes first. */
    int err = __real_bt_le_adv_start(&faster, marked, ad_len + 1, sd, sd_len);

    if (err == -EALREADY && calling) {
        calling = false;
        bt_le_adv_stop();
        err = __real_bt_le_adv_start(&faster, marked, ad_len + 1, sd, sd_len);
    }
    return err;
}

/* Search for a missing half in short turns, 5 ms in every 20 ms: nothing is received from the other
 * half meanwhile. ZMK's 30 ms turns make its keys and trackball slow. See find_dongle.c.
 */
int __real_bt_le_scan_start(const struct bt_le_scan_param *param, bt_le_scan_cb_t *callback);
int __wrap_bt_le_scan_start(const struct bt_le_scan_param *param, bt_le_scan_cb_t *callback) {
    struct bt_le_scan_param shorter = *param;

    shorter.interval = 32;
    shorter.window = 8;
    return __real_bt_le_scan_start(&shorter, callback);
}

static void count_half(struct bt_conn *conn, void *halves) {
    struct bt_conn_info info;

    if (bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_CENTRAL &&
        info.state == BT_CONN_STATE_CONNECTED) {
        (*(int *)halves)++;
    }
}

static void check(struct k_work *work) {
    int halves = 0;

    bt_conn_foreach(BT_CONN_TYPE_LE, count_half, &halves);

    bool missing = halves < CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS;

    if (missing && !calling) {
        /* Before the call, because the function above can run in between. Fails while ZMK is
         * advertising, which the halves hear as well.
         */
        calling = true;
        if (__real_bt_le_adv_start(CALL, &mark, 1, NULL, 0) != 0) {
            calling = false;
        }
    } else if (!missing && calling) {
        calling = false;
        bt_le_adv_stop();
    }
    k_work_reschedule(k_work_delayable_from_work(work), CHECK_EVERY);
}

static K_WORK_DELAYABLE_DEFINE(check_work, check);

static int start(void) {
    k_work_reschedule(&check_work, CHECK_EVERY);
    return 0;
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

/* Runs before the settings are opened. */
static int copy_settings(void) {
    static const uint32_t done = 0x474f4233;
    static uint8_t page[4096] __aligned(4);
    const struct flash_area *from, *to, *copied;
    uint32_t state = 0;

    if (flash_area_open(FIXED_PARTITION_ID(copied_partition), &copied) != 0 ||
        flash_area_open(FIXED_PARTITION_ID(normal_storage_partition), &from) != 0 ||
        flash_area_open(FIXED_PARTITION_ID(storage_partition), &to) != 0) {
        return 0;
    }
    flash_area_read(copied, 0, &state, sizeof(state));
    if (state == done) {
        return 0;
    }
    if (flash_area_erase(to, 0, to->fa_size) != 0) {
        return 0;
    }
    for (size_t at = 0; at < to->fa_size; at += sizeof(page)) {
        if (flash_area_read(from, at, page, sizeof(page)) != 0 ||
            flash_area_write(to, at, page, sizeof(page)) != 0) {
            return 0;
        }
    }
    if (flash_area_erase(copied, 0, copied->fa_size) == 0) {
        flash_area_write(copied, 0, &done, sizeof(done));
    }
    return 0;
}

SYS_INIT(copy_settings, POST_KERNEL, 99);
