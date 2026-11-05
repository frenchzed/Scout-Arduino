#pragma once
typedef enum { ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID, ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_UNDEFINED=-1 } esp_ota_img_states_t;
typedef struct { const char *label; } esp_partition_t;
const esp_partition_t* esp_ota_get_running_partition();
int esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t*);
int esp_ota_mark_app_valid_cancel_rollback(); int esp_ota_mark_app_invalid_rollback_and_reboot();
