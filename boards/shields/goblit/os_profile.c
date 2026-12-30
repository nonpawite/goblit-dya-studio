/*
 * SPDX-License-Identifier: MIT
 *
 * Mac and Windows profiles, remembered for each connection (USB and every Bluetooth slot).
 *   goblit,behavior-os-key:    runs its first binding on Mac and its second on Windows
 *   goblit,behavior-os-toggle: switches the selected connection to the other profile
 */

#include <zephyr/device.h>
#include <zephyr/settings/settings.h>
#include <drivers/behavior.h>

#include <zmk/behavior.h>
#include <zmk/endpoints.h>
#include <zmk/keymap.h>

#define SETTING "goblit/windows"

/* Bit 0 is USB, bit 1 is Bluetooth slot 1 and so on. A set bit means Windows. */
static uint32_t windows_connections;

static uint32_t selected_connection(void) {
    struct zmk_endpoint_instance selected = zmk_endpoint_get_selected();

    if (selected.transport == ZMK_TRANSPORT_NONE) {
        selected = zmk_endpoint_get_preferred();
    }
    return selected.transport == ZMK_TRANSPORT_BLE ? BIT(1 + selected.ble.profile_index) : BIT(0);
}

static int load(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    if (!settings_name_steq(name, "windows", NULL)) {
        return -ENOENT;
    }
    if (len != sizeof(windows_connections)) {
        return -EINVAL;
    }
    return MIN(read_cb(cb_arg, &windows_connections, sizeof(windows_connections)), 0);
}

SETTINGS_STATIC_HANDLER_DEFINE(goblit, "goblit", NULL, load, NULL, NULL);

static void save(struct k_work *work) {
    settings_save_one(SETTING, &windows_connections, sizeof(windows_connections));
}

static K_WORK_DELAYABLE_DEFINE(save_work, save);

/* ---- goblit,behavior-os-key ---- */

#define DT_DRV_COMPAT goblit_behavior_os_key

struct os_key_config {
    struct zmk_behavior_binding mac;
    struct zmk_behavior_binding windows;
};

struct os_key_data {
    /* Kept until release, so switching profile while a key is held can not leave it stuck. */
    const struct zmk_behavior_binding *pressed;
};

static int os_key_pressed(struct zmk_behavior_binding *binding,
                          struct zmk_behavior_binding_event event) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct os_key_config *cfg = dev->config;
    struct os_key_data *data = dev->data;

    if (data->pressed) {
        return -ENOTSUP;
    }
    data->pressed = (windows_connections & selected_connection()) ? &cfg->windows : &cfg->mac;
    return zmk_behavior_invoke_binding(data->pressed, event, true);
}

static int os_key_released(struct zmk_behavior_binding *binding,
                           struct zmk_behavior_binding_event event) {
    struct os_key_data *data = zmk_behavior_get_binding(binding->behavior_dev)->data;
    const struct zmk_behavior_binding *pressed = data->pressed;

    if (!pressed) {
        return -ENOTSUP;
    }
    data->pressed = NULL;
    return zmk_behavior_invoke_binding(pressed, event, false);
}

static const struct behavior_driver_api os_key_api = {
    .binding_pressed = os_key_pressed,
    .binding_released = os_key_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

#define OS_KEY_INST(n)                                                                             \
    static const struct os_key_config os_key_config_##n = {                                        \
        .mac = ZMK_KEYMAP_EXTRACT_BINDING(0, DT_DRV_INST(n)),                                      \
        .windows = ZMK_KEYMAP_EXTRACT_BINDING(1, DT_DRV_INST(n)),                                  \
    };                                                                                             \
    static struct os_key_data os_key_data_##n;                                                     \
    BEHAVIOR_DT_INST_DEFINE(n, NULL, NULL, &os_key_data_##n, &os_key_config_##n, POST_KERNEL,      \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &os_key_api);

DT_INST_FOREACH_STATUS_OKAY(OS_KEY_INST)

/* ---- goblit,behavior-os-toggle ---- */

#undef DT_DRV_COMPAT
#define DT_DRV_COMPAT goblit_behavior_os_toggle

static int os_toggle_pressed(struct zmk_behavior_binding *binding,
                             struct zmk_behavior_binding_event event) {
    windows_connections ^= selected_connection();
    k_work_reschedule(&save_work, K_MSEC(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE));
    return ZMK_BEHAVIOR_OPAQUE;
}

static int os_toggle_released(struct zmk_behavior_binding *binding,
                              struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api os_toggle_api = {
    .binding_pressed = os_toggle_pressed,
    .binding_released = os_toggle_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &os_toggle_api);
