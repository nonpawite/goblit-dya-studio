# The part that talks to the computer. ZMK turns USB off on the others.
if (CONFIG_ZMK_USB AND CONFIG_ZMK_BLE)
    zephyr_library()
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(ble_mouse_pacing.c)
    zephyr_library_sources(os_profile.c)
    zephyr_ld_options(
        -Wl,--wrap=zmk_hog_send_mouse_report
        -Wl,--wrap=bt_gatt_notify_cb
    )
    # Not without the dongle: the output keys are on the left half, so the right half alone could
    # not leave USB. Stock ZMK uses USB when it is plugged in and Bluetooth otherwise.
    if (NOT CONFIG_SHIELD_GOBLIT_SOLO)
        zephyr_library_sources(strict_output.c)
        zephyr_ld_options(
            -Wl,--wrap=zmk_usb_is_hid_ready
            -Wl,--wrap=zmk_ble_active_profile_is_connected
            -Wl,--wrap=bt_le_adv_start
            -Wl,--wrap=zmk_endpoint_set_preferred_transport
            -Wl,--wrap=zmk_endpoint_toggle_preferred_transport
        )
    endif()
endif()

if (CONFIG_ZMK_SPLIT_ROLE_CENTRAL AND CONFIG_ZMK_USB AND CONFIG_ZMK_BLE)
    # Uses the radio stack's private headers, so it gets its own library.
    set(goblit_controller ${ZEPHYR_BASE}/subsys/bluetooth/controller)
    zephyr_library_named(goblit_slot_steering)
    zephyr_library_include_directories(
        ${goblit_controller}
        ${goblit_controller}/include
        ${goblit_controller}/ll_sw
        ${goblit_controller}/ll_sw/nordic
        ${ZEPHYR_BASE}/subsys/bluetooth
    )
    zephyr_library_sources(slot_steering.c)
    zephyr_ld_options(
        -Wl,--wrap=lll_periph_prepare
        -Wl,--wrap=lll_central_prepare
        -Wl,--wrap=ull_conn_done
    )
endif()

if (CONFIG_SHIELD_GOBLIT_SOLO_LEFT)
    zephyr_library_named(goblit_left_mode)
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(left_mode.c)
    zephyr_library_sources(identity_left.c)
endif()

if (CONFIG_SHIELD_GOBLIT_SOLO_MAIN)
    zephyr_library_named(goblit_identity)
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(identity_right.c)
    zephyr_library_sources(rejoin_right.c)
    zephyr_library_sources(pairings_store.c pairings.c find_dongle.c one_address.c)
    zephyr_ld_options(
        -Wl,--wrap=bt_le_adv_start
        -Wl,--wrap=bt_le_scan_start
        -Wl,--wrap=bt_id_adv_random_addr_check
    )
endif()

if (CONFIG_SHIELD_GOBLIT_AUTO_DONGLE)
    zephyr_library_named(goblit_pairings)
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(identity_right.c)
    zephyr_library_sources(pairings_store.c pairings.c pairings_link.c call_halves.c one_address.c)
    zephyr_library_sources(faster_link.c)
    zephyr_ld_options(
        -Wl,--wrap=bt_id_adv_random_addr_check
        -Wl,--wrap=bt_le_scan_start
    )
endif()

if (CONFIG_SHIELD_GOBLIT_WITH_DONGLE)
    zephyr_library_named(goblit_pairings)
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(pairings_store.c pairings_link.c with_dongle.c)
endif()

if (CONFIG_SHIELD_GOBLIT_ALONE)
    zephyr_library_named(goblit_identity)
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(identity_alone.c)
    zephyr_library_sources(rejoin_alone.c)
    zephyr_ld_options(
        -Wl,--wrap=bt_le_adv_start
        -Wl,--wrap=zmk_ble_clear_bonds
        -Wl,--wrap=zmk_ble_clear_all_bonds
    )
endif()

# One radio packet per trackball movement between the right half and the dongle.
if (CONFIG_ZMK_INPUT_SPLIT)
    zephyr_library_named(goblit_split_motion)
    zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
    zephyr_library_sources(split_motion.c)
    if (CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
        zephyr_ld_options(-Wl,--wrap=zmk_input_split_report_peripheral_event)
    else()
        zephyr_ld_options(-Wl,--wrap=zmk_split_peripheral_report_event)
    endif()
endif()
