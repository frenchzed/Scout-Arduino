// BTstack's settings for the Scout. Based on BTstack's ESP32 port and Bluepad32's Pico W configuration,
// trimmed to what game controllers need, with smaller buffers so it fits next to Wi-Fi and the camera.
#ifndef BTSTACK_CONFIG_H
#define BTSTACK_CONFIG_H
#include "scout_bt_config.h"
#include "sdkconfig.h"

// Port
#define HAVE_ASSERT
#define HAVE_EMBEDDED_TIME_MS
#define HAVE_FREERTOS_INCLUDE_PREFIX
#define HAVE_FREERTOS_TASK_NOTIFICATIONS
#define HAVE_MALLOC

#define ENABLE_LOG_ERROR
#define ENABLE_LOG_INFO
#define ENABLE_PRINTF_HEXDUMP

// Bluetooth Classic (most controllers) and Bluetooth Low Energy
#define ENABLE_CLASSIC
#define ENABLE_BLE
#define ENABLE_L2CAP_ENHANCED_RETRANSMISSION_MODE
#define ENABLE_CROSS_TRANSPORT_KEY_DERIVATION
#define ENABLE_GATT_CLIENT_PAIRING
#define ENABLE_L2CAP_LE_CREDIT_BASED_FLOW_CONTROL_MODE
#define ENABLE_LE_CENTRAL
#define ENABLE_LE_DATA_LENGTH_EXTENSION
#define ENABLE_LE_PERIPHERAL
#define ENABLE_LE_PRIVACY_ADDRESS_RESOLUTION
#define ENABLE_LE_SECURE_CONNECTIONS
#define ENABLE_MICRO_ECC_FOR_LE_SECURE_CONNECTIONS

// Buffers. ESP32 port: 20 incoming packets of 1 KB, Bluepad32 on the Pico W: 3.
#define HCI_ACL_PAYLOAD_SIZE (1691 + 4)
#define ENABLE_HCI_CONTROLLER_TO_HOST_FLOW_CONTROL
#define HCI_HOST_ACL_PACKET_LEN 1024
#define HCI_HOST_ACL_PACKET_NUM 3
#define HCI_HOST_SCO_PACKET_LEN 0 // No audio
#define HCI_HOST_SCO_PACKET_NUM 0

// Paired controllers kept, in the "BTstack" NVS namespace
#define NVM_NUM_LINK_KEYS 16
#define NVM_NUM_DEVICE_DB_ENTRIES 16
#define MAX_ATT_DB_SIZE 512
#endif
