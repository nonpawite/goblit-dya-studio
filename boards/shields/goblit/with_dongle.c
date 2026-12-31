/*
 * SPDX-License-Identifier: MIT
 *
 * The right half with the dongle: goes back to the other firmware (find_dongle.c) when the dongle
 * does not connect or is gone. See pairings.h.
 */

#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/reboot.h>

#include <zmk/event_manager.h>
#include <zmk/events/split_peripheral_status_changed.h>

#include "identity.h"
#include "pairings.h"
#include "second_firmware.h"

/* Enough for a dongle that is just starting. */
#define SEARCH_MS 8000
/* After sleep: the dongle may not be here any more, and somebody wants to type. */
#define SHORT_SEARCH_MS 2000
/* After a lost connection. The connection counts as lost after 2 s of silence. */
#define LOST_MS 300
/* A connection that ends sooner did not work: the pairing is wrong. */
#define WORKS_MS 3000

static bool connected;
static bool worked;
static int64_t search_until;
static uint8_t note;

bool dongle_connected(void) { return connected; }

static void find_other_pairing(const struct bt_bond_info *info, void *other) {
    bt_addr_le_t shared;

    if (pairings_address(&shared) && !bt_addr_le_eq(&info->addr, &shared)) {
        *(bool *)other = true;
    }
}

/* The dongle used its own address until it got the shared one. Pair with it again. */
static bool forget_old_address(void) {
    bool other = false;

    bt_foreach_bond(BT_ID_DEFAULT, find_other_pairing, &other);
    if (other) {
        bt_unpair(BT_ID_DEFAULT, NULL);
    }
    return other;
}

static void restart(uint8_t new_note) {
    NOTE = new_note;
    NRF_POWER->GPREGRET = SKIP_BOOTLOADER;
    sys_reboot(SYS_REBOOT_WARM);
}

static void give_up(struct k_work *work) {
    if (connected) {
        return;
    }
    if (worked || note == NOTE_KEPT) {
        restart(0);
    }
    forget_old_address();
    restart(NOTE_NOT_FOUND);
}

static K_WORK_DELAYABLE_DEFINE(give_up_work, give_up);

static void it_works(struct k_work *work) {
    worked = true;
    /* Kept through sleep, so this firmware starts again at once. */
    NOTE = NOTE_KEPT;
}

static K_WORK_DELAYABLE_DEFINE(it_works_work, it_works);

static void start_again(struct k_work *work) { restart(NOTE_HEARD); }

static K_WORK_DELAYABLE_DEFINE(start_again_work, start_again);

void pairings_in_sync(void) {
    if (forget_old_address()) {
        /* The dongle restarts as well, and needs a moment to hear this. */
        k_work_reschedule(&start_again_work, K_SECONDS(1));
    }
}

static int listener(const zmk_event_t *eh) {
    const struct zmk_split_peripheral_status_changed *status =
        as_zmk_split_peripheral_status_changed(eh);

    /* Also raised for every failed try. */
    if (!status || status->connected == connected) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    connected = status->connected;
    if (connected) {
        k_work_cancel_delayable(&give_up_work);
        k_work_reschedule(&it_works_work, K_MSEC(WORKS_MS));
    } else {
        k_work_cancel_delayable(&it_works_work);
        if (worked) {
            NOTE = 0;
            search_until = k_uptime_get() + LOST_MS;
        }
        k_work_reschedule(&give_up_work, K_MSEC(MAX(search_until - k_uptime_get(), 0)));
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(goblit_with_dongle, listener);
ZMK_SUBSCRIPTION(goblit_with_dongle, zmk_split_peripheral_status_changed);

static int read_address(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg,
                        void *address) {
    if (len == sizeof(bt_addr_le_t)) {
        read_cb(cb_arg, address, len);
    }
    return 0;
}

/* The dongle uses the address of the right half towards the computer, so this firmware needs
 * another one. Runs before Bluetooth starts.
 */
static int use_own_address(void) {
    uint32_t factory[] = {NRF_FICR->DEVICEADDR[0], NRF_FICR->DEVICEADDR[1]};
    bt_addr_le_t own = {.type = BT_ADDR_LE_RANDOM};
    bt_addr_le_t stored = {0};

    note = NOTE & ~NOTE_STARTED;
    NOTE = 0;
    search_until = note == NOTE_KEPT ? SHORT_SEARCH_MS : SEARCH_MS;

    if (settings_subsys_init() != 0) {
        return 0;
    }
    memcpy(own.a.val, factory, sizeof(own.a.val));
    own.a.val[0] ^= 1;
    BT_ADDR_SET_STATIC(&own.a);
    settings_load_subtree_direct("bt/id", read_address, &stored);
    if (!bt_addr_le_eq(&own, &stored)) {
        settings_save_one("bt/id", &own, sizeof(own));
    }
    return 0;
}

SYS_INIT(use_own_address, APPLICATION, 45);
BUILD_ASSERT(CONFIG_ZMK_BLE_INIT_PRIORITY > 45);

static int start(void) {
    k_work_reschedule(&give_up_work, K_MSEC(search_until));
    return 0;
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
