#pragma once
#include <esphome/core/defines.h>
#ifdef USE_HOMEKEY
#include <nvs.h>
#include <cstdint>
#include <vector>
#include "ddk/store/CredentialStore.h"
#include "ddk/store/Issuer.h"
#include "ddk/store/ReaderIdentity.h"

namespace esphome {
namespace homekit {

/// HomeKey reader data (reader key, issuers and their endpoints) for DigitalDoorKey, kept in NVS
/// under "READERDATA". The MessagePack layout is the one HK-HomeKit-Lib used, so a reader keeps
/// its keys when updated from earlier firmware and earlier firmware can still read them.
/// Not thread-safe: callers hold LockEntity::readerDataMutex.
class HKCredentialStore : public ddk::CredentialStore {
 public:
  void begin(nvs_handle handle);

  // ddk::CredentialStore
  const ddk::ReaderIdentity &reader_identity() const override { return identity_; }
  void provision_identity(const ddk::ReaderIdentity &identity) override;
  ddk::span<ddk::Issuer> issuers() override { return ddk::span<ddk::Issuer>(issuers_.data(), issuers_.size()); }
  void save() override;

  const std::vector<ddk::Issuer> &issuer_list() const { return issuers_; }
  /// Adds an issuer (a HomeKit controller's Ed25519 key) unless it exists; true if added
  bool add_issuer(const std::vector<uint8_t> &id, const uint8_t *public_key, size_t len);
  /// Removes an issuer and its endpoints; true if it existed
  bool remove_issuer(const std::vector<uint8_t> &id);
  /// Forgets the reader key (Apple Home removed it); issuers are kept
  void erase_reader_key();
  /// Forgets everything and removes it from NVS
  void erase_all();

  /// The NVS layout (MessagePack), as HK-HomeKit-Lib wrote it; separate so it can be tested on a PC
  static std::vector<uint8_t> encode(const ddk::ReaderIdentity &identity, const std::vector<ddk::Issuer> &issuers);
  static bool decode(const uint8_t *data, size_t len, ddk::ReaderIdentity &identity, std::vector<ddk::Issuer> &issuers);

 private:
  void load_();
  nvs_handle handle_{0};
  ddk::ReaderIdentity identity_;
  std::vector<ddk::Issuer> issuers_;
};

}  // namespace homekit
}  // namespace esphome
#endif
