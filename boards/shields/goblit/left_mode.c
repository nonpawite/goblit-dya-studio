/*
 * SPDX-License-Identifier: MIT
 *
 * The left half without a dongle holds two firmwares. This one always starts first and looks for
 * the right half. A key press while the right half is missing starts the other one (goblit_alone),
 * which connects to the computer by itself until it hears the right half (rejoin_alone.c), or until
 * the next power-on or wake.
 */

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/reboot.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/events/split_peripheral_status_changed.h>

#include "identity.h"
#include "second_firmware.h"

#define START_ALONE 0xA1

/* Time for the right half to answer after a start. Too short is no disaster: the other firmware
 * comes back.
 */
#define SEARCH_MS 3000
/* A connection counts as lost after 2 s of silence (CONFIG_ZMK_SPLIT_BLE_PREF_TIMEOUT in
 * goblit_solo_main.conf). So keys from those 2 s went nowhere, and there is little reason to wait
 * any longer. A right half that was only out of reach answers within the rest.
 */
#define SILENCE_MS 2000
#define LOST_MS 300

#define ALONE_START FIXED_PARTITION_OFFSET(alone_partition)
#define ALONE_SIZE FIXED_PARTITION_SIZE(alone_partition)

static int start_alone(void) {
    if (NOTE == START_ALONE) {
        NOTE = 0;
        if (second_firmware_present(ALONE_START, ALONE_SIZE)) {
            second_firmware_start(ALONE_START);
        }
    }
    return 0;
}

SYS_INIT(start_alone, EARLY, 0);

static bool connected;
static int64_t search_until = SEARCH_MS;
static int64_t last_key = -SILENCE_MS;

static void go_alone(struct k_work *work) {
    if (!connected && second_firmware_present(ALONE_START, ALONE_SIZE)) {
        NOTE = START_ALONE;
        NRF_POWER->GPREGRET = SKIP_BOOTLOADER;
        sys_reboot(SYS_REBOOT_WARM);
    }
}

static K_WORK_DELAYABLE_DEFINE(go_alone_work, go_alone);

static void go_alone_after_search(void) {
    k_work_reschedule(&go_alone_work, K_MSEC(MAX(search_until - k_uptime_get(), 0)));
}

static int listener(const zmk_event_t *eh) {
    const struct zmk_split_peripheral_status_changed *status =
        as_zmk_split_peripheral_status_changed(eh);
    const struct zmk_position_state_changed *key = as_zmk_position_state_changed(eh);

    if (status) {
        /* Also raised for every failed try, so only a lost connection starts the search again. */
        if (connected && !status->connected) {
            search_until = k_uptime_get() + LOST_MS;
            if (k_uptime_get() - last_key < SILENCE_MS) {
                go_alone_after_search();
            }
        }
        connected = status->connected;
    } else if (key && key->state) {
        last_key = k_uptime_get();
        if (!connected) {
            go_alone_after_search();
        }
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(goblit_left_mode, listener);
ZMK_SUBSCRIPTION(goblit_left_mode, zmk_split_peripheral_status_changed);
ZMK_SUBSCRIPTION(goblit_left_mode, zmk_position_state_changed);
