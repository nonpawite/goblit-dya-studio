/*
 * SPDX-License-Identifier: MIT
 *
 * Makes the computer see one keyboard with and without the dongle. The dongle takes over the address
 * and the pairings of the right half, and also its pairing with the left half. So the left half
 * finds the dongle without knowing about it.
 *
 * The right half holds two firmwares:
 *   goblit_solo_main:   works without the dongle, starts the other one when it hears the dongle
 *                       (find_dongle.c)
 *   goblit_with_dongle: works for the dongle, starts the first one when the dongle is gone
 *                       (with_dongle.c)
 *
 * The pairings are kept as a numbered set in pairings_partition. pairings.c raises the number when
 * they change and applies a newer set at start. pairings_link.c brings the right half and the dongle
 * to the same set over their encrypted link.
 *
 * The dongle and both halves must offer the computer the same Bluetooth services, so options that
 * add a service have to be the same in goblit_solo_main.conf, goblit_alone.conf and
 * goblit_auto_dongle.conf.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/bluetooth/bluetooth.h>

/* The same kind of records as in identity.h, sorted by name. */
#define PAIRINGS_MAX 2048
#define PAIRINGS_MAGIC 0x474f4232

struct pairings {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t crc;
    uint8_t records[PAIRINGS_MAX];
} __aligned(4);

/* The stored set. Version 0 means that there is none. */
extern struct pairings pairings;

void pairings_load(void);
/* Stores a set and makes it the current one. */
int pairings_store(const struct pairings *set);
/* The address the computer knows. False if there is none yet. */
bool pairings_address(bt_addr_le_t *address);

/* Dongle: this side has a new set, tell the right half (pairings_link.c). */
void pairings_changed(void);

/* Right half with the dongle: both have the same set now (with_dongle.c). */
void pairings_in_sync(void);
bool dongle_connected(void);

/* Right half without the dongle: do not advertise, a look for the dongle or a restart is going on
 * (find_dongle.c).
 */
bool right_half_is_busy(void);

/* Dongle: advertises to the computer, or calls the halves (call_halves.c). */
int dongle_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad, size_t ad_len,
                     const struct bt_data *sd, size_t sd_len);

/* In the advertising data of the dongle: "manufacturer" 0xffff, which is reserved for tests. */
#define DONGLE_MARK 0xff, 0xff, 'G', 'o', 'D'

/* What the firmwares of the right half tell each other in NOTE (second_firmware.h). */
enum {
    NOTE_HEARD = 0xB1,      /* The dongle is there, look for it */
    NOTE_KEPT = 0xB2,       /* The dongle was there before sleep, look for it only shortly */
    NOTE_NOT_FOUND = 0xB3,  /* The dongle did not connect, ignore it for a while */
    NOTE_STARTED = 0x40,    /* Added by the first firmware. If the second one crashes, the first one
                               does not start it again. */
};
