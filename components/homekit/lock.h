#pragma once
#include <esphome/core/defines.h>
#ifdef USE_LOCK
#include <atomic>
#include <esphome/core/application.h>
#include <hap.h>
#include <hap_apple_servs.h>
#include <hap_apple_chars.h>
#include "hap_entity.h"
#ifdef USE_HOMEKEY
#include <nvs.h>
#include "const.h"
#include <HK_HomeKit.h>
#include <ddk/session/Flow.h>
#include <ddk/session/Session.h>
#include <ddk/transport/NfcChannel.h>
#include "hk_store.h"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <esphome/components/homekey_reader/homekey_reader.h>
#include <esphome/core/base_automation.h>
#include "automation.h"
#endif

namespace esphome
{
  namespace homekit
  {
    class LockEntity : public HAPEntity
    {
    private:
      static constexpr const char* TAG = "LockEntity";
      lock::Lock* ptrToLock;
      hap_tlv8_val_t management = {
        .buf = 0,
        .buflen = 0
      };
      #ifdef USE_HOMEKEY
      static nvs_handle savedHKdata;
      static HKCredentialStore hkStore;  // reader key, issuers and endpoints (DigitalDoorKey)
      uint8_t tlv8_data[128];
      static homekey_reader::HomeKeyReader* nfc_ctx;
      // HomeKit controller id -> HomeKey issuer id, so an issuer can be removed with its controller
      static std::map<std::string, std::vector<uint8_t>> controllerIssuers;
      // hkStore is written from the HomeKit task and read in the main loop
      static std::recursive_mutex readerDataMutex;
      static int lastFlow;
      static uint32_t lastDurationMs;
      // The reader's ephemeral key takes ~130 ms on an ESP32-C3 (no ECC hardware). A session (and
      // with it the key) is made in advance while idle, used for one tap only.
      static ddk::NfcChannel::Callback hkExchange;
      static std::unique_ptr<ddk::Session> preparedSession;
      static std::atomic<bool> preparedStale;  // reader identity changed since the session was made
      static uint32_t nfcMs;
      static bool reader_provisioned();
      static void prepare_session();
      static uint32_t successCount;
      static uint32_t failCount;
      std::vector<uint8_t> nfcSupportedConfBuffer{ 0x01, 0x01, 0x10, 0x02, 0x01, 0x10 };
      std::map<HKFinish, std::vector<uint8_t>> hk_color_vals = { {TAN, {0x01, 0x04, 0xce, 0xd5, 0xda, 0x00}}, {GOLD, {0x01, 0x04, 0xaa, 0xd6, 0xec, 0x00}}, {SILVER, {0x01, 0x04, 0xe3, 0xe3, 0xe3, 0x00}}, {BLACK, {0x01, 0x04, 0x00, 0x00, 0x00, 0x00}} };
      std::unique_ptr<hap_tlv8_val_t> hkFinishTlvData;
      hap_tlv8_val_t nfcSupportedConf = {
        .buf = nfcSupportedConfBuffer.data(),
        .buflen = nfcSupportedConfBuffer.size()
      };
      std::vector<HKAuthTrigger *> triggers_onhk_;
      std::vector<HKFailTrigger *> triggers_onhk_fail_;
      static int nfcAccess_write(hap_write_data_t write_data[], int count, void* serv_priv, void* write_priv);
      static void hap_event_handler(hap_event_t event, void* data);
      static void update_ecp();
      static void load_controller_map();
      static void save_controller_map();
      void run_homekey();
      #endif
      static void on_lock_update(lock::Lock* obj);
      static int lock_write(hap_write_data_t write_data[], int count, void* serv_priv, void* write_priv);
      static int acc_identify(hap_acc_t* ha);


      public:
      LockEntity(lock::Lock* lockPtr);
      void setup();
      /// Passes lock requests from Apple Home to the ESPHome lock (called from HAPAccessory::loop)
      void loop();
      /// Target state requested by Apple Home: -1 none, 0 unlock, 1 lock (set from the HomeKit task)
      std::atomic<int> pendingTarget{-1};
      private:
      static constexpr uint32_t LOCK_CONFIRM_TIMEOUT_MS = 20000;
      int requestedTarget{-1};   // last request passed to the lock, until confirmed or timed out
      uint32_t requestedAt{0};
      uint32_t transitionSince{0};     // when the lock entered Locking/Unlocking (0: not in transition)
      bool transitionReverted{false};
      void revert_target_to_current();
      public:
      #ifdef USE_HOMEKEY
      void set_nfc_ctx(homekey_reader::HomeKeyReader* ctx);
      void set_hk_hw_finish(HKFinish color);
      void register_onhk_trigger(HKAuthTrigger* trig);
      void register_onhkfail_trigger(HKFailTrigger* trig);
      // Diagnostics, for template sensors in YAML (homekit::LockEntity::hk_...())
      static size_t hk_issuer_count();
      static size_t hk_endpoint_count();
      static std::string hk_reader_gid();
      static int hk_paired_controllers();
      static const char* hk_last_flow();
      static uint32_t hk_last_duration_ms() { return lastDurationMs; }
      static uint32_t hk_success_count() { return successCount; }
      static uint32_t hk_fail_count() { return failCount; }
      #endif
    };
  }
}
#endif
