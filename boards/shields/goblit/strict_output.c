/*
 * SPDX-License-Identifier: MIT
 *
 * Strict output selection for the dongle. Stock ZMK falls back to the other output when the
 * selected one is not ready, and advertises over Bluetooth even while USB is selected.
 *   USB selected:       no advertising, connected hosts are dropped, never types over Bluetooth
 *   Bluetooth selected: never types over USB
 *
 * ZMK has no option for this, so CMakeLists.txt wraps these functions with the linker (--wrap).
 * Only calls from other source files are wrapped: ble.c still sees the real connection state.
 */

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>

#include <zmk/ble.h>
#include <zmk/endpoints.h>

#if IS_ENABLED(CONFIG_SHIELD_GOBLIT_AUTO_DONGLE)
#include "pairings.h"
#endif

static bool selected(enum zmk_transport transport) {
    return zmk_endpoint_get_preferred_transport() == transport;
}

bool __real_zmk_usb_is_hid_ready(void);
bool __wrap_zmk_usb_is_hid_ready(void) {
    return selected(ZMK_TRANSPORT_USB) && __real_zmk_usb_is_hid_ready();
}

bool __real_zmk_ble_active_profile_is_connected(void);
bool __wrap_zmk_ble_active_profile_is_connected(void) {
    return selected(ZMK_TRANSPORT_BLE) && __real_zmk_ble_active_profile_is_connected();
}

int __real_bt_le_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad,
                           size_t ad_len, const struct bt_data *sd, size_t sd_len);
int __wrap_bt_le_adv_start(const struct bt_le_adv_param *param, const struct bt_data *ad,
                           size_t ad_len, const struct bt_data *sd, size_t sd_len) {
    /* Must be an error: on success ble.c would record that it is advertising. */
    if (!selected(ZMK_TRANSPORT_BLE)) {
        return -ECANCELED;
    }
#if IS_ENABLED(CONFIG_SHIELD_GOBLIT_AUTO_DONGLE)
    return dongle_adv_start(param, ad, ad_len, sd, sd_len);
#else
    return __real_bt_le_adv_start(param, ad, ad_len, sd, sd_len);
#endif
}

static void disconnect_host(struct bt_conn *conn, void *data) {
    struct bt_conn_info info;

    /* The dongle is the peripheral towards hosts, and the central towards the keyboard halves. */
    if (bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_PERIPHERAL) {
        bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
    }
}

static void apply_selection(void) {
    /* Setting the unchanged name makes ble.c stop advertising and start it again if allowed. */
    zmk_ble_set_device_name((char *)bt_get_name());

    if (!selected(ZMK_TRANSPORT_BLE)) {
        bt_conn_foreach(BT_CONN_TYPE_LE, disconnect_host, NULL);
    }
}

int __real_zmk_endpoint_set_preferred_transport(enum zmk_transport transport);
int __wrap_zmk_endpoint_set_preferred_transport(enum zmk_transport transport) {
    int ret = __real_zmk_endpoint_set_preferred_transport(transport);
    apply_selection();
    return ret;
}

int __real_zmk_endpoint_toggle_preferred_transport(void);
int __wrap_zmk_endpoint_toggle_preferred_transport(void) {
    int ret = __real_zmk_endpoint_toggle_preferred_transport();
    apply_selection();
    return ret;
}
