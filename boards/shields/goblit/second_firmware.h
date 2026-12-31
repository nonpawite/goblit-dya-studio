/*
 * SPDX-License-Identifier: MIT
 *
 * Each half holds two firmwares. The one at the start of the flash always starts first. To run the
 * other one, it leaves a note in GPREGRET2, restarts, and jumps before anything is set up, so that
 * the other firmware finds the chip as after a reset.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/devicetree.h>
#include <zephyr/toolchain.h>

#include <soc.h>

/* Kept through a restart, and not used by the bootloader (that one uses GPREGRET). */
#define NOTE NRF_POWER->GPREGRET2

static inline bool second_firmware_present(uint32_t start, uint32_t size) {
    const uint32_t *vectors = (const uint32_t *)start;

    return vectors[0] > DT_REG_ADDR(DT_CHOSEN(zephyr_sram)) &&
           vectors[0] <= DT_REG_ADDR(DT_CHOSEN(zephyr_sram)) + DT_REG_SIZE(DT_CHOSEN(zephyr_sram)) &&
           vectors[1] > start && vectors[1] < start + size;
}

static inline void second_firmware_start(uint32_t start) {
    const uint32_t *vectors = (const uint32_t *)start;

    __asm__ volatile("cpsid i\n"
                     "msr msp, %0\n"
                     "msr control, %2\n"
                     "isb\n"
                     "msr basepri, %2\n"
                     "cpsie i\n"
                     "bx %1\n"
                     :
                     : "r"(vectors[0]), "r"(vectors[1]), "r"(0));
    CODE_UNREACHABLE;
}
