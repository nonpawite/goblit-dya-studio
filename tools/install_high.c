/*
 * SPDX-License-Identifier: MIT
 *
 * The program inside the files made by install_high.py. The bootloader can only write below 0xad000.
 * It puts this program at 0x26000 and the firmware at STAGE. This program copies the firmware to its
 * place, writes a report where the bootloader can read it, and returns to the bootloader.
 *
 * To build it, link with -nostdlib and this script, and put the binary into install_high.py:
 *   SECTIONS { . = 0x26000; .text : { *(.text.vectors) *(.text*) *(.rodata*) } }
 * Compiler options: -mcpu=cortex-m4 -mthumb -Os -ffreestanding -fno-tree-loop-distribute-patterns
 */

#include <stdint.h>

#define REG(address) (*(volatile uint32_t *)(address))
#define NVMC_READY REG(0x4001e400)
#define NVMC_CONFIG REG(0x4001e504)
#define NVMC_ERASEPAGE REG(0x4001e508)
#define GPREGRET REG(0x4000051c)
#define AIRCR REG(0xe000ed0c)

#define PAGE 0x1000
#define JOB 0x27000    /* target, end of the area to erase, size, all in bytes */
#define STAGE 0x30000
#define REPORT 0xa2000 /* below the pairings, not used by any firmware */
#define DONE 0x444f4e45

static void wait(void) {
    while (!NVMC_READY) {
    }
}

static void erase(uint32_t page) {
    NVMC_CONFIG = 2;
    wait();
    NVMC_ERASEPAGE = page;
    wait();
    NVMC_CONFIG = 0;
    wait();
}

static void write(uint32_t address, uint32_t value) {
    NVMC_CONFIG = 1;
    wait();
    REG(address) = value;
    wait();
    NVMC_CONFIG = 0;
    wait();
}

__attribute__((noreturn)) void install(void) {
    uint32_t target = REG(JOB);
    uint32_t end = REG(JOB + 4);
    uint32_t size = REG(JOB + 8);
    uint32_t wrong = 0;

    __asm__ volatile("cpsid i");
    /* Never touch the bootloader (0xf4000) or the storage of the normal firmware (0xec000). */
    if (target >= 0xad000 && end <= 0xec000 && target + size <= end) {
        for (uint32_t page = target; page < end; page += PAGE) {
            erase(page);
        }
        for (uint32_t at = 0; at < size; at += 4) {
            write(target + at, REG(STAGE + at));
        }
        for (uint32_t at = 0; at < size; at += 4) {
            wrong += REG(target + at) != REG(STAGE + at);
        }
    } else {
        wrong = 0xffffffff;
    }
    erase(REPORT);
    write(REPORT + 4, wrong);
    write(REPORT + 8, REG(JOB + 12));
    write(REPORT, DONE);

    /* The bootloader waits for the next file instead of starting this again. */
    GPREGRET = 0x57;
    __asm__ volatile("dsb");
    AIRCR = 0x05fa0004;
    while (1) {
    }
}

__attribute__((section(".text.vectors"), used)) static void (*const vectors[])(void) = {
    (void (*)(void))0x20040000,
    install,
};
