/*
 * SPDX-License-Identifier: MIT
 *
 * Brings the right half and the dongle to the same set of pairings. See pairings.h.
 *
 * Each side says which set it has. The side with the higher number sends its set in parts. With the
 * same number but different sets, the right half wins. The right half asks until both are the same,
 * so lost messages do no harm.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/reboot.h>

#include <soc.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/split/central.h>
#include <zmk/split/peripheral.h>
#include <zmk/split/transport/types.h>

#include "identity.h"
#include "pairings.h"

#define DONGLE IS_ENABLED(CONFIG_SHIELD_GOBLIT_AUTO_DONGLE)

#define EVENT "gi2"
#define PART 92
/* In place of the offset: no data, only which set the sender has. */
#define HELLO 0xffff

/* See BETWEEN_PARTS in identity_right.c. */
#define BETWEEN_PARTS K_MSEC(500)
#define ASK_AGAIN K_SECONDS(5)
/* Do not restart the dongle during typing. */
#define QUIET_MS 2000

struct part {
    uint32_t version;
    uint32_t crc;
    uint16_t size;
    uint16_t offset;
    uint8_t data[PART];
} __packed;

static struct pairings incoming;
static size_t received;
static size_t sent;
static bool sending;

static void transmit(uint16_t offset) {
    struct part part = {.version = pairings.version,
                        .crc = pairings.crc,
                        .size = pairings.size,
                        .offset = offset};

    if (offset != HELLO) {
        memcpy(part.data, &pairings.records[offset], MIN(pairings.size - offset, PART));
    }

#if DONGLE
    struct zmk_split_relay_event_payload payload = {
        .header = {.event_data_size = sizeof(part), .event_type_size = strlen(EVENT)},
        .event_type = EVENT,
    };

    memcpy(payload.event_data, &part, sizeof(part));
    zmk_split_central_send_relay_event(&payload);
#else
    struct zmk_split_transport_peripheral_event event = {
        .type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_RELAY_EVENT,
        .data = {.relay_event = {.header = {.event_data_size = sizeof(part),
                                            .event_type_size = strlen(EVENT)},
                                 .event_type = EVENT}},
    };

    memcpy(event.data.relay_event.event_data, &part, sizeof(part));
    zmk_split_peripheral_report_event(&event);
#endif
}

static void send_next(struct k_work *work) {
    /* The answer to the last part comes at once and must not be missed. */
    sending = sent + PART < pairings.size;
    transmit(sent);
    sent += PART;
    if (!sending) {
        return;
    }
    k_work_reschedule(k_work_delayable_from_work(work), BETWEEN_PARTS);
}

static K_WORK_DELAYABLE_DEFINE(send_work, send_next);

static bool same(const struct part *other) {
    return other->version == pairings.version && other->crc == pairings.crc;
}

static bool mine_is_newer(const struct part *other) {
    return pairings.version > other->version ||
           (!DONGLE && pairings.version == other->version && !same(other));
}

#if DONGLE

static int64_t last_key;

static void restart(struct k_work *work) {
    int64_t wait = last_key + QUIET_MS - k_uptime_get();

    if (wait > 0) {
        k_work_reschedule(k_work_delayable_from_work(work), K_MSEC(wait));
        return;
    }
    NRF_POWER->GPREGRET = SKIP_BOOTLOADER;
    sys_reboot(SYS_REBOOT_WARM);
}

static K_WORK_DELAYABLE_DEFINE(restart_work, restart);

void pairings_changed(void) { transmit(HELLO); }

static void now_the_same(void) {}

#else

static bool in_sync;

static void ask(struct k_work *work) {
    if (dongle_connected() && !in_sync && !sending) {
        transmit(HELLO);
    }
    k_work_reschedule(k_work_delayable_from_work(work), ASK_AGAIN);
}

static K_WORK_DELAYABLE_DEFINE(ask_work, ask);

static int start(void) {
    pairings_load();
    k_work_reschedule(&ask_work, ASK_AGAIN);
    return 0;
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

static void now_the_same(void) {
    in_sync = true;
    pairings_in_sync();
}

#endif

static void heard_hello(const struct part *hello) {
    if (sending) {
        return;
    }
    if (same(hello)) {
        now_the_same();
        if (DONGLE) {
            transmit(HELLO);
        }
        return;
    }
#if !DONGLE
    in_sync = false;
#endif
    if (mine_is_newer(hello)) {
        sending = true;
        sent = 0;
        k_work_reschedule(&send_work, K_NO_WAIT);
    } else {
        transmit(HELLO);
    }
}

static void heard_part(const struct part *part) {
    if (same(part) || mine_is_newer(part) || part->size > PAIRINGS_MAX) {
        return;
    }
    if (part->offset == 0) {
        received = 0;
        memset(&incoming, 0, sizeof(incoming));
        incoming.magic = PAIRINGS_MAGIC;
        incoming.version = part->version;
        incoming.size = part->size;
        incoming.crc = part->crc;
    }
    /* After a lost part, wait for the next round from the start. */
    if (part->version != incoming.version || part->crc != incoming.crc ||
        part->size != incoming.size || part->offset != received || received >= part->size) {
        return;
    }

    size_t len = MIN(part->size - received, PART);

    memcpy(&incoming.records[received], part->data, len);
    received += len;
    if (received == part->size && crc32_ieee(incoming.records, received) == part->crc &&
        pairings_store(&incoming) == 0) {
        transmit(HELLO);
        now_the_same();
#if DONGLE
        /* pairings.c applies the new set at start. */
        k_work_reschedule(&restart_work, K_SECONDS(1));
#endif
    }
}

static int listener(const zmk_event_t *eh) {
    const struct zmk_relay_event_received *relay = as_zmk_relay_event_received(eh);
    struct part part;

#if DONGLE
    if (as_zmk_position_state_changed(eh)) {
        last_key = k_uptime_get();
    }
#endif
    if (!relay || strcmp(relay->event_name, EVENT) != 0 ||
        relay->event_data_size != sizeof(part)) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    memcpy(&part, relay->event_data, sizeof(part));
    if (part.offset == HELLO) {
        heard_hello(&part);
    } else {
        heard_part(&part);
    }
    return ZMK_EV_EVENT_HANDLED;
}

ZMK_LISTENER(goblit_pairings_link, listener);
ZMK_SUBSCRIPTION(goblit_pairings_link, zmk_relay_event_received);
#if DONGLE
ZMK_SUBSCRIPTION(goblit_pairings_link, zmk_position_state_changed);
#endif
