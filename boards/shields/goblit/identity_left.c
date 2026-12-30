/*
 * SPDX-License-Identifier: MIT
 *
 * Keeps the pairings the right half sends, for when the left half works alone. See identity.h.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/crc.h>

#include <zmk/event_manager.h>
#include <zmk/split/peripheral.h>

#include "identity.h"

#define PARTITION FIXED_PARTITION_ID(identity_partition)

/* Header and records together, so that they can be written at once. */
static struct {
    struct identity_header header;
    uint8_t records[IDENTITY_MAX];
} __aligned(4) incoming;
static size_t received;

static uint32_t stored_crc(void) {
    const struct flash_area *area;
    struct identity_header header = {0};

    if (flash_area_open(PARTITION, &area) == 0) {
        flash_area_read(area, 0, &header, sizeof(header));
        flash_area_close(area);
    }
    return header.magic == IDENTITY_MAGIC ? header.crc : 0;
}

static int store(void) {
    const struct flash_area *area;
    int err = flash_area_open(PARTITION, &area);

    if (err) {
        return err;
    }
    err = flash_area_erase(area, 0, area->fa_size);
    /* The header goes last: without it the records do not count. */
    if (!err) {
        err = flash_area_write(area, sizeof(incoming.header), incoming.records,
                               ROUND_UP(incoming.header.size, 4));
    }
    if (!err) {
        err = flash_area_write(area, 0, &incoming.header, sizeof(incoming.header));
    }
    flash_area_close(area);
    return err;
}

static void confirm(uint32_t crc) {
    struct zmk_split_transport_peripheral_event event = {
        .type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_RELAY_EVENT,
        .data = {.relay_event = {.header = {.event_data_size = sizeof(crc),
                                            .event_type_size = strlen(IDENTITY_EVENT)},
                                 .event_type = IDENTITY_EVENT}},
    };

    memcpy(event.data.relay_event.event_data, &crc, sizeof(crc));
    zmk_split_peripheral_report_event(&event);
}

static int listener(const zmk_event_t *eh) {
    const struct zmk_relay_event_received *relay = as_zmk_relay_event_received(eh);
    struct identity_part part;

    if (!relay || strcmp(relay->event_name, IDENTITY_EVENT) != 0 ||
        relay->event_data_size != sizeof(part)) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    memcpy(&part, relay->event_data, sizeof(part));

    if (part.offset == 0) {
        if (part.crc == stored_crc()) {
            confirm(part.crc);
            return ZMK_EV_EVENT_HANDLED;
        }
        received = 0;
        memset(incoming.records, 0, sizeof(incoming.records));
        incoming.header = (struct identity_header){
            .magic = IDENTITY_MAGIC, .size = part.size, .crc = part.crc};
    }
    /* After a lost part, wait for the next round from the start. */
    if (part.size > IDENTITY_MAX || part.size != incoming.header.size ||
        part.crc != incoming.header.crc || part.offset != received || received >= part.size) {
        return ZMK_EV_EVENT_HANDLED;
    }

    size_t len = MIN(part.size - received, IDENTITY_PART);

    memcpy(&incoming.records[received], part.data, len);
    received += len;
    if (received == part.size && crc32_ieee(incoming.records, received) == part.crc &&
        store() == 0) {
        confirm(part.crc);
    }
    return ZMK_EV_EVENT_HANDLED;
}

ZMK_LISTENER(goblit_identity, listener);
ZMK_SUBSCRIPTION(goblit_identity, zmk_relay_event_received);
