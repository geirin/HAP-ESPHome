#pragma once
#include <esphome/core/defines.h>
#ifdef USE_BINARY_SENSOR
#include <esphome/core/application.h>
#include <esphome/components/binary_sensor/binary_sensor.h>
#include <hap.h>
#include <hap_apple_servs.h>
#include <hap_apple_chars.h>
#include <cstring>
#include "hap_entity.h"

namespace esphome {
namespace homekit {

/// An ESPHome binary sensor as a HomeKit sensor. The HomeKit service follows device_class:
/// motion -> motion sensor, occupancy/presence -> occupancy sensor, moisture -> leak sensor,
/// smoke -> smoke sensor, carbon_monoxide/gas -> carbon monoxide sensor, anything else
/// (door, window, opening, garage_door, none) -> contact sensor. Apple Home can notify on each.
class BinarySensorEntity : public HAPEntity {
 private:
  static constexpr const char *TAG = "BinarySensorEntity";
  enum Kind { CONTACT, MOTION, OCCUPANCY, LEAK, SMOKE, CO };
  binary_sensor::BinarySensor *sensorPtr;
  Kind kind{CONTACT};

  const char *service_uuid_() const {
    switch (kind) {
      case MOTION:
        return HAP_SERV_UUID_MOTION_SENSOR;
      case OCCUPANCY:
        return HAP_SERV_UUID_OCCUPANCY_SENSOR;
      case LEAK:
        return HAP_SERV_UUID_LEAK_SENSOR;
      case SMOKE:
        return HAP_SERV_UUID_SMOKE_SENSOR;
      case CO:
        return HAP_SERV_UUID_CARBON_MONOXIDE_SENSOR;
      default:
        return HAP_SERV_UUID_CONTACT_SENSOR;
    }
  }
  const char *char_uuid_() const {
    switch (kind) {
      case MOTION:
        return HAP_CHAR_UUID_MOTION_DETECTED;
      case OCCUPANCY:
        return HAP_CHAR_UUID_OCCUPANCY_DETECTED;
      case LEAK:
        return HAP_CHAR_UUID_LEAK_DETECTED;
      case SMOKE:
        return HAP_CHAR_UUID_SMOKE_DETECTED;
      case CO:
        return HAP_CHAR_UUID_CARBON_MONOXIDE_DETECTED;
      default:
        return HAP_CHAR_UUID_CONTACT_SENSOR_STATE;
    }
  }
  // HomeKit contact sensor state: 0 = contact (closed), 1 = no contact (open); ESPHome: true = open
  static uint8_t value_(bool on) { return on ? 1 : 0; }

  void on_update_(bool on) {
    hap_acc_t *acc = hap_acc_get_by_aid(hap_get_unique_aid(std::to_string(hap_entity_hash(sensorPtr)).c_str()));
    if (acc == nullptr)
      return;
    hap_serv_t *hs = hap_acc_get_serv_by_uuid(acc, service_uuid_());
    hap_char_t *hc = hap_serv_get_char_by_uuid(hs, char_uuid_());
    if (hc == nullptr)
      return;
    hap_val_t val;
    if (kind == MOTION) {
      val.b = on;
    } else {
      val.u = value_(on);
    }
    hap_char_update_val(hc, &val);
  }
  static int acc_identify(hap_acc_t *ha) {
    ESP_LOGI(TAG, "Accessory identified");
    return HAP_SUCCESS;
  }

 public:
  BinarySensorEntity(binary_sensor::BinarySensor *sensorPtr)
      : HAPEntity({{MODEL, "HAP-BINARY-SENSOR"}}), sensorPtr(sensorPtr) {}

  void setup() {
    char dc_buf[MAX_DEVICE_CLASS_LENGTH];
    const char *dc = sensorPtr->get_device_class_to(dc_buf);
    if (dc != nullptr) {
      if (!strcmp(dc, "motion"))
        kind = MOTION;
      else if (!strcmp(dc, "occupancy") || !strcmp(dc, "presence"))
        kind = OCCUPANCY;
      else if (!strcmp(dc, "moisture"))
        kind = LEAK;
      else if (!strcmp(dc, "smoke"))
        kind = SMOKE;
      else if (!strcmp(dc, "carbon_monoxide") || !strcmp(dc, "gas"))
        kind = CO;
    }
    const bool on = sensorPtr->has_state() && sensorPtr->state;

    hap_acc_cfg_t acc_cfg = {
        .model = strdup(accessory_info[MODEL]),
        .manufacturer = strdup(accessory_info[MANUFACTURER]),
        .fw_rev = strdup(accessory_info[FW_REV]),
        .hw_rev = NULL,
        .pv = strdup("1.1.0"),
        .cid = HAP_CID_BRIDGE,
        .identify_routine = acc_identify,
    };
    std::string accessory_name = hap_entity_name(sensorPtr);
    acc_cfg.name = strdup(accessory_info[NAME] == NULL ? accessory_name.c_str() : accessory_info[NAME]);
    acc_cfg.serial_num = strdup(accessory_info[SN] == NULL ? std::to_string(hap_entity_hash(sensorPtr)).c_str()
                                                           : accessory_info[SN]);
    hap_acc_t *accessory = hap_acc_create(&acc_cfg);
    hap_serv_t *service = nullptr;
    switch (kind) {
      case MOTION:
        service = hap_serv_motion_sensor_create(on);
        break;
      case OCCUPANCY:
        service = hap_serv_occupancy_sensor_create(value_(on));
        break;
      case LEAK:
        service = hap_serv_leak_sensor_create(value_(on));
        break;
      case SMOKE:
        service = hap_serv_smoke_sensor_create(value_(on));
        break;
      case CO:
        service = hap_serv_carbon_monoxide_sensor_create(value_(on));
        break;
      default:
        service = hap_serv_contact_sensor_create(value_(on));
        break;
    }
    hap_acc_add_serv(accessory, service);
    hap_add_bridged_accessory(accessory, hap_get_unique_aid(std::to_string(hap_entity_hash(sensorPtr)).c_str()));
    sensorPtr->add_on_state_callback([this](bool v) { this->on_update_(v); });
    ESP_LOGI(TAG, "Binary sensor '%s' linked to HomeKit", accessory_name.c_str());
  }
};

}  // namespace homekit
}  // namespace esphome
#endif
