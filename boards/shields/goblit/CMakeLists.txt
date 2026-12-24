if (CONFIG_ZMK_SPLIT_ROLE_CENTRAL AND CONFIG_ZMK_USB AND CONFIG_ZMK_BLE)
    zephyr_library()
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(strict_output.c)
    zephyr_library_sources(ble_mouse_pacing.c)
    zephyr_library_sources(os_profile.c)
    zephyr_ld_options(
        -Wl,--wrap=zmk_usb_is_hid_ready
        -Wl,--wrap=zmk_ble_active_profile_is_connected
        -Wl,--wrap=bt_le_adv_start
        -Wl,--wrap=zmk_endpoint_set_preferred_transport
        -Wl,--wrap=zmk_endpoint_toggle_preferred_transport
        -Wl,--wrap=zmk_hog_send_mouse_report
        -Wl,--wrap=bt_gatt_notify_cb
    )
endif()
