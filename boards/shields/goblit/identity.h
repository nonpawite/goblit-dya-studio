/*
 * SPDX-License-Identifier: MIT
 *
 * Makes the computer see one keyboard, whichever half it talks to without the dongle. A computer
 * knows a Bluetooth keyboard by its address and pairing key. The right half sends both to the left
 * half, which uses them when it works alone:
 *   identity_right.c: collects the pairings and sends them (right half)
 *   identity_left.c:  keeps them in identity_partition (left half, first firmware)
 *   identity_alone.c: takes them over at start (left half, second firmware)
 *
 * The link between the halves is encrypted. Both halves must offer the computer the same Bluetooth
 * services, so options that add a service have to be the same in goblit_solo_main.conf and
 * goblit_alone.conf.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Records of: name length, value length, name, value. */
#define IDENTITY_MAX 2048
#define IDENTITY_MAGIC 0x474f4231

/* Start of identity_partition, followed by the records. */
struct identity_header {
    uint32_t magic;
    uint32_t size;
    uint32_t crc;
};

/* Right to left: a part of the records. Left to right: only the crc, when it has them all. */
#define IDENTITY_EVENT "gid"
#define IDENTITY_PART 96

struct identity_part {
    uint32_t crc;
    uint16_t size;
    uint16_t offset;
    uint8_t data[IDENTITY_PART];
} __attribute__((packed));

/* Right half: whether the left half is connected (identity_right.c). */
bool left_half_connected(void);

/* In NRF_POWER->GPREGRET before a restart: the bootloader starts the firmware at once (its
 * DFU_MAGIC_SKIP). Otherwise it first waits 0.5 s for a second tap on the reset button.
 */
#define SKIP_BOOTLOADER 0x6d

/* Left half alone: whether it is about to restart for the right half (rejoin_alone.c). */
bool alone_is_leaving(void);
