/*
 * SPDX-License-Identifier: MIT
 *
 * Keeps the radio slots of the two halves clear of the computer's slots. The dongle's one radio
 * serves all three links, each every 7.5 ms. The computer sets the time of its own slots by its own
 * clock, so they drift slowly across the slots of the halves. While they overlap, for about half a
 * minute at a time, the links take turns and every second mouse update is skipped.
 *
 * The dongle sets the slot times of the halves, so it can move them. Here it moves each half in
 * steps of one timer tick (30.5 us) to a fixed distance after the computer's slot and holds it
 * there. Without a computer (USB), it only keeps the halves apart from each other: they can start
 * too close, and since both follow the same clock they stay like that. One half then gets nothing
 * through for up to 2 s. The halves find their slot again after such a step, because they listen at
 * least 47 us early and late. They widen that by the clock accuracy the dongle declares, which is
 * why goblit_dongle.conf declares a less accurate clock.
 *
 * CMakeLists.txt wraps the three functions below with the linker (--wrap).
 */

#include <stdlib.h>

#include <soc.h>
#include <zephyr/bluetooth/hci_types.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

#include "hal/cpu.h"
#include "hal/ccm.h"
#include "hal/ticker.h"

#include "util/util.h"
#include "util/mem.h"
#include "util/memq.h"
#include "util/mfifo.h"
#include "util/mayfly.h"
#include "util/dbuf.h"

#include "ticker/ticker.h"

#include "pdu_df.h"
#include "lll/pdu_vendor.h"
#include "pdu.h"

#include "lll.h"
#include "lll/lll_df_types.h"
#include "lll_conn.h"

#include "ll_sw/ull_tx_queue.h"

#include "ull_conn_types.h"
#include "ull_internal.h"

#define HALVES 2
/* 7.5 ms, in Bluetooth's 1.25 ms units and in us. */
#define HALF_INTERVAL 6
#define PERIOD_US 7500
/* Where the halves belong, in us after the computer's slot. The slots are about 0.3 ms (computer)
 * and 0.85 ms (half) long. The free time at the end lets movement reach the computer's next slot.
 */
#define FIRST_HALF_US 1200
#define SECOND_HALF_US 2800
/* Without a computer: at least this far apart. */
#define APART_US (SECOND_HALF_US - FIRST_HALF_US)
/* Closer than this is good enough. */
#define DEADBAND_US 60
/* One step after every slot in which the half answered: it just heard where its slot is. A half that
 * sleeps does not see the steps, so then only one step in this many slots: about 250 ppm, faster
 * than two clocks drift.
 */
#define SLOTS_PER_STEP 16
/* A computer that was not heard for this long is no reference. */
#define STALE_US 1000000
/* A half that is pushed out can be silent for almost 2 s, its connection timeout. */
#define HALF_GONE_US 2500000

struct slot {
    uint32_t ticks;
    uint16_t handle;
    /* The slots come back at the same place after this time, in us. */
    uint16_t period;
    bool valid;
};

static struct slot computer;
static struct half {
    struct slot slot;
    /* Distance to the computer's slot in us, or -1 without a computer to follow. */
    int after_computer;
    uint8_t wait;
} halves[HALVES];

static uint32_t us_since(uint32_t now, uint32_t then) {
    return HAL_TICKER_TICKS_TO_US((now - then) & HAL_TICKER_CNTR_MASK);
}

void __real_lll_periph_prepare(void *param);
void __real_lll_central_prepare(void *param);
void __real_ull_conn_done(struct node_rx_event_done *done);

void __wrap_lll_periph_prepare(void *param) {
    struct lll_prepare_param *p = param;
    struct lll_conn *lll = p->param;

    /* Several computers can be connected. Follow the one in use: only that one gets a slot in
     * every interval, the others sleep through most of theirs.
     */
    if (!computer.valid || computer.handle == lll->handle || p->lazy == 0 ||
        us_since(p->ticks_at_expire, computer.ticks) > STALE_US) {
        /* Slots of the halves line up only with multiples of half their interval. */
        computer.valid = lll->interval % (HALF_INTERVAL / 2) == 0;
        computer.handle = lll->handle;
        computer.ticks = p->ticks_at_expire;
        /* With 11.25 ms the computer has two places, 3.75 ms apart. Keep both free. */
        computer.period = lll->interval % HALF_INTERVAL ? PERIOD_US / 2 : PERIOD_US;
    }
    __real_lll_periph_prepare(param);
}

void __wrap_lll_central_prepare(void *param) {
    struct lll_prepare_param *p = param;
    struct lll_conn *lll = p->param;
    struct half *half = NULL;

    for (int i = 0; i < HALVES; i++) {
        if (halves[i].slot.valid && halves[i].slot.handle == lll->handle) {
            half = &halves[i];
        }
    }
    for (int i = 0; i < HALVES && !half; i++) {
        if (!halves[i].slot.valid ||
            us_since(p->ticks_at_expire, halves[i].slot.ticks) > STALE_US) {
            half = &halves[i];
        }
    }
    if (half) {
        half->slot = (struct slot){
            .ticks = p->ticks_at_expire,
            .handle = lll->handle,
            .valid = lll->interval == HALF_INTERVAL,
        };

        uint32_t since = us_since(p->ticks_at_expire, computer.ticks);
        half->after_computer = computer.valid && since <= STALE_US ? since % computer.period : -1;
    }
    __real_lll_central_prepare(param);
}

static void move(struct half *half, bool later) {
    half->wait = SLOTS_PER_STEP - 1;
    /* A full queue only means that this step is skipped. */
    (void)ticker_update(TICKER_INSTANCE_ID_CTLR, TICKER_USER_ID_ULL_HIGH,
                        TICKER_ID_CONN_BASE + half->slot.handle, later, !later, 0, 0, 0, 0, NULL,
                        NULL);
}

static void keep_apart(struct half *half, const struct half *other) {
    uint32_t ticks = half->slot.ticks, before = other->slot.ticks;
    /* The slot of the other half can already be the next one. */
    bool next = (ticks - before) & BIT(HAL_TICKER_CNTR_MSBIT);
    uint32_t distance = next ? us_since(before, ticks) : us_since(ticks, before);

    if (!other->slot.valid || distance > HALF_GONE_US) {
        return;
    }
    distance %= PERIOD_US;
    if (next) {
        distance = PERIOD_US - distance;
    }
    if (distance < APART_US) {
        move(half, true);
    } else if (distance > PERIOD_US - APART_US) {
        move(half, false);
    }
}

static void steer(uint16_t handle, bool answered) {
    struct half *half = NULL, *other = NULL;

    for (int i = 0; i < HALVES; i++) {
        if (halves[i].slot.valid && halves[i].slot.handle == handle) {
            half = &halves[i];
            other = &halves[1 - i];
        }
    }
    if (!half) {
        return;
    }
    if (half->wait && !answered) {
        half->wait--;
        return;
    }
    if (half->after_computer < 0) {
        keep_apart(half, other);
        return;
    }

    /* The halves keep their order, so they never have to pass each other or the computer. */
    bool second = other->slot.valid && other->after_computer >= 0 &&
                  other->after_computer < half->after_computer;
    int off = half->after_computer - (second ? SECOND_HALF_US : FIRST_HALF_US);
    if (abs(off) <= DEADBAND_US) {
        return;
    }
    move(half, off < 0);
}

void __wrap_ull_conn_done(struct node_rx_event_done *done) {
    struct ll_conn *conn = CONTAINER_OF(done->param, struct ll_conn, ull);
    uint16_t handle = conn->lll.handle;
    bool is_half = conn->lll.role == BT_HCI_ROLE_CENTRAL;
    bool answered = done->extra.crc_valid && !done->extra.is_aborted;

    __real_ull_conn_done(done);
    /* The handle is cleared when the connection just ended. */
    if (is_half && conn->lll.handle == handle && handle != 0xFFFF) {
        steer(handle, answered);
    }
}
