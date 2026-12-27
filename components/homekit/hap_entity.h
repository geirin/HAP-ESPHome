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
    /// Key for the HomeKit accessory id (aid). It is the legacy ESPHome object_id hash
    /// (EntityBase::get_object_id_hash(), deprecated in 2026.12), computed the same way, so
    /// accessories keep their aid and existing pairings in Apple Home stay valid.
    inline uint32_t hap_entity_hash(const EntityBase *entity) {
      char buf[ENTITY_NAME_BUF_SIZE];
      size_t len = entity->write_name_to(buf, sizeof(buf));
      return fnv1_hash_object_id(buf, len, entity->has_own_name());
    }

    /// The entity name as a std::string (EntityBase::get_name() is deprecated in 2026.11)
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