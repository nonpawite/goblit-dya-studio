/*
 * SPDX-License-Identifier: MIT
 *
 * Calls the left half back when it works alone. The left half alone listens for the address both
 * halves share (rejoin_alone.c). ZMK already sends it while this half waits for a computer. This
 * file sends it in the remaining case: a computer is connected and the left half is missing.
 */

#include <errno.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>

#include "identity.h"
#include "pairings.h"

#define CHECK_EVERY K_SECONDS(2)

/* Not connectable. The left half listens 170 ms at a time, so it hears every second one or so. */
#define CALL                                                                                       \
    BT_LE_ADV_PARAM(BT_LE_ADV_OPT_USE_IDENTITY, BT_GAP_MS_TO_ADV_INTERVAL(290),                    \
                    BT_GAP_MS_TO_ADV_INTERVAL(300), NULL)

static bool calling;

int __real_bt_le_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad,
                           size_t ad_len, const struct bt_data *sd, size_t sd_len);
/* There is one advertiser, and the computer comes first. */
int __wrap_bt_le_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad,
                           size_t ad_len, const struct bt_data *sd, size_t sd_len) {
    if (right_half_is_busy()) {
        /* Must be an error: on success ble.c would record that it is advertising. */
        return -ECANCELED;
    }

    int err = __real_bt_le_adv_start(param, ad, ad_len, sd, sd_len);

    if (err == -EALREADY && calling) {
        calling = false;
        bt_le_adv_stop();
        err = __real_bt_le_adv_start(param, ad, ad_len, sd, sd_len);
    }
    return err;
}

static void check(struct k_work *work) {
    bool missing = !left_half_connected() && !right_half_is_busy();

    if (missing && !calling) {
        /* Before the call, because the function above can run in between. Fails while ZMK is
         * advertising, which the left half hears as well.
         */
        calling = true;
        if (__real_bt_le_adv_start(CALL, NULL, 0, NULL, 0) != 0) {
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
