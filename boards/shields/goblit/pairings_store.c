/*
 * SPDX-License-Identifier: MIT
 *
 * Keeps the numbered set of pairings in flash. See pairings.h.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/crc.h>

#include "pairings.h"

#define PARTITION FIXED_PARTITION_ID(pairings_partition)
#define HEADER offsetof(struct pairings, records)

struct pairings pairings;

void pairings_load(void) {
    const struct flash_area *area;
    bool good = false;

    if (flash_area_open(PARTITION, &area) == 0) {
        good = flash_area_read(area, 0, &pairings, sizeof(pairings)) == 0 &&
               pairings.magic == PAIRINGS_MAGIC && pairings.size <= PAIRINGS_MAX &&
               crc32_ieee(pairings.records, pairings.size) == pairings.crc;
        flash_area_close(area);
    }
    if (!good) {
        memset(&pairings, 0, sizeof(pairings));
    }
}

int pairings_store(const struct pairings *set) {
    const struct flash_area *area;
    int err = flash_area_open(PARTITION, &area);

    if (err) {
        return err;
    }
    err = flash_area_erase(area, 0, area->fa_size);
    /* The header goes last: without it the records do not count. */
    if (!err) {
        err = flash_area_write(area, HEADER, set->records, ROUND_UP(set->size, 4));
    }
    if (!err) {
        err = flash_area_write(area, 0, set, HEADER);
    }
    flash_area_close(area);
    if (!err) {
        pairings = *set;
    }
    return err;
}

bool pairings_address(bt_addr_le_t *address) {
    static const char name[] = "bt/id";

    for (size_t at = 0; at + 2 <= pairings.size;) {
        size_t name_len = pairings.records[at];
        size_t len = pairings.records[at + 1];
        const uint8_t *record = &pairings.records[at + 2];

        if (name_len == strlen(name) && memcmp(record, name, name_len) == 0 &&
            len == sizeof(*address)) {
            memcpy(address, record + name_len, len);
            return true;
        }
        at += 2 + name_len + len;
    }
    return false;
}
