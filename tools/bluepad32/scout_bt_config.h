// What ESP-IDF's menuconfig would define for Bluepad32 and BTstack's ESP32 port (see their Kconfig files).
// make_library.py includes it at the top of every source file of the library.
#pragma once
#define CONFIG_BTSTACK_INTERNAL_BT 1           // The ESP32's own Bluetooth controller
#define CONFIG_BLUEPAD32_PLATFORM_CUSTOM 1     // The Scout's code handles the controllers (gamepad.cpp)
#define CONFIG_BLUEPAD32_MAX_DEVICES 2         // Controllers connected at once. The core's controller allows 2.
#define CONFIG_BLUEPAD32_GAP_SECURITY 1        // Needed by some controllers, e.g. the Switch Pro
#define CONFIG_BLUEPAD32_LOG_LEVEL 1           // Errors only: Bluepad32 is very talkative
// No CONFIG_BLUEPAD32_ENABLE_BLE_BY_DEFAULT: Bluetooth Classic controllers only (see gamepad.cpp)
#define CONFIG_BLUEPAD32_MAX_ALLOWLIST 4
