// The running image's entry in the boot data, and how often it was confirmed.
#pragma once
typedef int esp_err_t;
#define ESP_OK 0
struct esp_partition_t {};
enum esp_ota_img_states_t { ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID };
extern esp_ota_img_states_t fakeImageState;
extern int imageConfirmations;
inline const esp_partition_t* esp_ota_get_running_partition() { static esp_partition_t p; return &p; }
inline esp_err_t esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* s) { *s = fakeImageState; return ESP_OK; }
inline esp_err_t esp_ota_mark_app_valid_cancel_rollback() { imageConfirmations++; fakeImageState = ESP_OTA_IMG_VALID; return ESP_OK; }
