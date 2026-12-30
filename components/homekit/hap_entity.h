#pragma once
#include "const.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include <string>
#include <esp_log.h>
#include <map>

namespace esphome
{
  namespace homekit
  {
    /// Key for the HomeKit accessory id (aid). Replaces EntityBase::get_object_id_hash(), which is
    /// deprecated in ESPHome 2026.12, using only current ESPHome APIs. It computes the same value as
    /// the old function did: do not change it, or every accessory gets a new aid and Apple Home
    /// sees it as a new accessory (pairing, rooms, automations and HomeKey must be set up again).
    inline uint32_t hap_entity_hash(const EntityBase *entity) {
      char buf[ENTITY_NAME_BUF_SIZE];
      size_t len = entity->write_name_to(buf, sizeof(buf));
      return fnv1_hash_object_id(buf, len, entity->has_own_name());
    }

    /// The entity name as a std::string. Replaces EntityBase::get_name(), which is deprecated in
    /// ESPHome 2026.11.
    inline std::string hap_entity_name(const EntityBase *entity) {
      char buf[ENTITY_NAME_BUF_SIZE];
      size_t len = entity->write_name_to(buf, sizeof(buf));
      return std::string(buf, len);
    }

    class HAPEntity
    {
    private:
      static constexpr const char* TAG = "HAPEntity";
    protected:
      std::map<AInfo, const char*> accessory_info = { {NAME, NULL}, {MODEL, "HAP-GENERIC"}, {SN, NULL}, {MANUFACTURER, "rednblkx"}, {FW_REV, "0.1"} };
    public:
      HAPEntity(){ }
      HAPEntity(std::map<AInfo, const char*> accessory_info) { setInfo(accessory_info); }
      void setInfo(std::map<AInfo, const char*> info) {
        for (const auto& pair : info) {
          if (this->accessory_info.find(pair.first) != this->accessory_info.end()) {
            this->accessory_info[pair.first] = pair.second;
          }
        }
      }
      void virtual setup() { ESP_LOGI(TAG, "Uninmplemented!"); }
    };
  }
}