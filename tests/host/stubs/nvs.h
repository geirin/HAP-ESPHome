#pragma once
// Host test stand-in for ESP-IDF NVS: blobs kept in memory
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

typedef uint32_t nvs_handle;
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_NVS_NOT_FOUND 0x1102

inline std::map<std::string, std::vector<uint8_t>> &fake_nvs() {
  static std::map<std::string, std::vector<uint8_t>> m;
  return m;
}
inline esp_err_t nvs_get_blob(nvs_handle, const char *key, void *out, size_t *len) {
  auto it = fake_nvs().find(key);
  if (it == fake_nvs().end())
    return ESP_ERR_NVS_NOT_FOUND;
  if (out != nullptr) {
    if (*len < it->second.size())
      return -1;
    memcpy(out, it->second.data(), it->second.size());
  }
  *len = it->second.size();
  return ESP_OK;
}
inline esp_err_t nvs_set_blob(nvs_handle, const char *key, const void *data, size_t len) {
  fake_nvs()[key].assign(static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + len);
  return ESP_OK;
}
inline esp_err_t nvs_erase_key(nvs_handle, const char *key) {
  fake_nvs().erase(key);
  return ESP_OK;
}
inline esp_err_t nvs_commit(nvs_handle) { return ESP_OK; }
inline const char *esp_err_to_name(esp_err_t e) { return e == ESP_OK ? "ESP_OK" : "error"; }
