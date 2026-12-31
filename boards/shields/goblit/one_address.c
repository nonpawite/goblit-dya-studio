/*
 * SPDX-License-Identifier: MIT
 *
 * Lets the right half and the dongle call (rejoin_right.c, call_halves.c) while ZMK searches for a
 * half. Zephyr refuses to start non-connectable advertising with the identity address during a
 * search that uses the identity address as well (CONFIG_BT_SCAN_WITH_IDENTITY, set by ZMK), because
 * two identities would overwrite each other's address. Here there is only one.
 *
 * CMakeLists.txt wraps the function with the linker (--wrap).
 */

#include <zephyr/bluetooth/bluetooth.h>

BUILD_ASSERT(CONFIG_BT_ID_MAX == 1 && IS_ENABLED(CONFIG_BT_SCAN_WITH_IDENTITY) &&
             !IS_ENABLED(CONFIG_BT_PRIVACY));

bool __wrap_bt_id_adv_random_addr_check(const struct bt_le_adv_param *param) { return true; }
