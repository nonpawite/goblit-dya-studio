/*
 * SPDX-License-Identifier: MIT
 *
 * Sends each trackball movement from the right half to the dongle as one radio packet. Stock ZMK
 * sends X and Y as two packets, which doubles the right half's radio time and the dongle's queue.
 *
 * The right half packs X and Y into one event, the dongle unpacks it. A dongle with this file also
 * understands a right half without it, but not the other way round: flash the dongle first.
 *
 * CMakeLists.txt wraps one function on each side with the linker (--wrap).
 */

#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

/* An event type nothing else uses. The value holds X in the high half and Y in the low half. */
#define EV_PACKED_XY INPUT_EV_VENDOR_START

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)

int __real_zmk_input_split_report_peripheral_event(uint8_t reg, uint8_t type, uint16_t code,
                                                   int32_t value, bool sync);

int __wrap_zmk_input_split_report_peripheral_event(uint8_t reg, uint8_t type, uint16_t code,
                                                   int32_t value, bool sync) {
    if (type != EV_PACKED_XY) {
        return __real_zmk_input_split_report_peripheral_event(reg, type, code, value, sync);
    }

    int16_t x = (int16_t)((uint32_t)value >> 16);
    int16_t y = (int16_t)((uint32_t)value & 0xFFFF);

    int err = __real_zmk_input_split_report_peripheral_event(reg, INPUT_EV_REL, INPUT_REL_X, x,
                                                             false);
    int err_y = __real_zmk_input_split_report_peripheral_event(reg, INPUT_EV_REL, INPUT_REL_Y, y,
                                                               true);
    return err ? err : err_y;
}

#else

#include <zmk/split/transport/types.h>

int __real_zmk_split_peripheral_report_event(
    const struct zmk_split_transport_peripheral_event *event);

/* Input events all arrive on the input thread, so this needs no lock. */
static struct zmk_split_transport_peripheral_event held_x;
static bool holding;

int __wrap_zmk_split_peripheral_report_event(
    const struct zmk_split_transport_peripheral_event *event) {
    if (event->type != ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_INPUT_EVENT) {
        return __real_zmk_split_peripheral_report_event(event);
    }

    bool rel = event->data.input_event.type == INPUT_EV_REL;
    int32_t value = event->data.input_event.value;
    bool fits = value == (int16_t)value;

    if (holding) {
        holding = false;
        if (rel && fits && event->data.input_event.code == INPUT_REL_Y &&
            event->data.input_event.sync &&
            event->data.input_event.reg == held_x.data.input_event.reg) {
            struct zmk_split_transport_peripheral_event packed = *event;
            uint32_t x = (uint16_t)held_x.data.input_event.value;

            packed.data.input_event.type = EV_PACKED_XY;
            packed.data.input_event.value = (int32_t)((x << 16) | (uint16_t)value);
            return __real_zmk_split_peripheral_report_event(&packed);
        }
        __real_zmk_split_peripheral_report_event(&held_x);
    }

    /* X that is not the last event of its movement: Y follows at once. */
    if (rel && fits && event->data.input_event.code == INPUT_REL_X &&
        !event->data.input_event.sync) {
        held_x = *event;
        holding = true;
        return 0;
    }

    return __real_zmk_split_peripheral_report_event(event);
}

#endif
