#include <esphome/core/defines.h>
#ifdef USE_HOMEKEY
#include "hk_store.h"
#include "hk_msgpack.h"
#include <esp_log.h>
#include <algorithm>

namespace esphome {
namespace homekit {

static const char *const TAG = "HKStore";
static constexpr const char *NVS_KEY_READER_DATA = "READERDATA";

// --- MessagePack <-> DigitalDoorKey types (keys as HK-HomeKit-Lib's readerData_t) ---------------

static void write_endpoint(msgpack::Writer &w, const ddk::Endpoint &e) {
  w.map(7);
  w.str("counter");
  w.uint(e.counter);
  w.str("endpointId");
  w.bytes(e.id);
  w.str("endpoint_key_x");
  w.bytes(e.public_key_x);
  w.str("key_type");
  w.uint(static_cast<uint8_t>(e.key_type));
  w.str("last_used_at");
  w.uint(e.used_at);
  w.str("persistent_key");
  w.bytes(e.persistent_key);
  w.str("publicKey");
  w.bytes(e.public_key);
}

static void write_issuer(msgpack::Writer &w, const ddk::Issuer &i) {
  w.map(4);
  w.str("endpoints");
  w.array(i.endpoints.size());
  for (const auto &e : i.endpoints)
    write_endpoint(w, e);
  w.str("issuerId");
  w.bytes(i.id);
  w.str("issuer_key_x");
  w.bytes(i.public_key_x);
  w.str("publicKey");
  w.bytes(i.public_key);
}

static std::vector<uint8_t> field_bytes(const msgpack::Value &obj, const char *key) {
  const msgpack::Value *v = obj.get(key);
  return v ? v->bytes() : std::vector<uint8_t>{};
}

static uint64_t field_uint(const msgpack::Value &obj, const char *key, uint64_t def = 0) {
  const msgpack::Value *v = obj.get(key);
  return v ? v->as_uint(def) : def;
}

// --- store --------------------------------------------------------------------------------------

void HKCredentialStore::begin(nvs_handle handle) {
  handle_ = handle;
  load_();
}

std::vector<uint8_t> HKCredentialStore::encode(const ddk::ReaderIdentity &identity,
                                               const std::vector<ddk::Issuer> &issuers) {
  msgpack::Writer w;
  w.map(6);
  w.str("group_identifier");
  w.bytes(identity.group_identifier);
  w.str("issuers");
  w.array(issuers.size());
  for (const auto &i : issuers)
    write_issuer(w, i);
  w.str("reader_key_x");
  w.bytes(identity.public_key_x);
  w.str("reader_private_key");
  w.bytes(identity.private_key);
  w.str("reader_public_key");
  w.bytes(identity.public_key);
  w.str("unique_identifier");
  w.bytes(identity.sub_identifier);
  return std::move(w.buf);
}

bool HKCredentialStore::decode(const uint8_t *data, size_t len, ddk::ReaderIdentity &identity,
                               std::vector<ddk::Issuer> &issuers) {
  identity = {};
  issuers.clear();
  msgpack::Value root;
  if (!msgpack::Reader(data, len).read(root) || root.type != msgpack::Value::MAP)
    return false;
  identity.private_key = field_bytes(root, "reader_private_key");
  identity.public_key = field_bytes(root, "reader_public_key");
  identity.public_key_x = field_bytes(root, "reader_key_x");
  identity.group_identifier = field_bytes(root, "group_identifier");
  identity.sub_identifier = field_bytes(root, "unique_identifier");
  const msgpack::Value *iss = root.get("issuers");
  if (iss != nullptr && iss->type == msgpack::Value::ARRAY) {
    for (const auto &iv : iss->arr) {
      if (iv.type != msgpack::Value::MAP)
        continue;
      ddk::Issuer issuer;
      issuer.id = field_bytes(iv, "issuerId");
      issuer.public_key = field_bytes(iv, "publicKey");
      issuer.public_key_x = field_bytes(iv, "issuer_key_x");
      const msgpack::Value *endpoints = iv.get("endpoints");
      if (endpoints != nullptr && endpoints->type == msgpack::Value::ARRAY) {
        for (const auto &ev : endpoints->arr) {
          if (ev.type != msgpack::Value::MAP)
            continue;
          ddk::Endpoint e;
          e.id = field_bytes(ev, "endpointId");
          e.public_key = field_bytes(ev, "publicKey");
          e.public_key_x = field_bytes(ev, "endpoint_key_x");
          e.persistent_key = field_bytes(ev, "persistent_key");
          e.used_at = static_cast<uint32_t>(field_uint(ev, "last_used_at"));
          e.counter = static_cast<uint8_t>(field_uint(ev, "counter"));
          e.key_type = static_cast<ddk::KeyType>(field_uint(ev, "key_type", 2));
          if (!e.id.empty())
            issuer.endpoints.push_back(std::move(e));
        }
      }
      if (!issuer.id.empty())
        issuers.push_back(std::move(issuer));
    }
  }
  return true;
}

void HKCredentialStore::load_() {
  identity_ = {};
  issuers_.clear();
  size_t len = 0;
  if (nvs_get_blob(handle_, NVS_KEY_READER_DATA, nullptr, &len) != ESP_OK || len == 0) {
    ESP_LOGD(TAG, "No HomeKey reader data in NVS");
    return;
  }
  std::vector<uint8_t> buf(len);
  if (nvs_get_blob(handle_, NVS_KEY_READER_DATA, buf.data(), &len) != ESP_OK) {
    ESP_LOGE(TAG, "Could not read HomeKey reader data from NVS");
    return;
  }
  if (!decode(buf.data(), buf.size(), identity_, issuers_)) {
    ESP_LOGE(TAG, "HomeKey reader data in NVS is invalid; starting without it");
    return;
  }
  ESP_LOGD(TAG, "Loaded HomeKey reader data: %s, %d issuers", identity_.private_key.empty() ? "no reader key" : "reader key",
           (int) issuers_.size());
}

void HKCredentialStore::save() {
  std::vector<uint8_t> buf = encode(identity_, issuers_);
  esp_err_t set = nvs_set_blob(handle_, NVS_KEY_READER_DATA, buf.data(), buf.size());
  esp_err_t commit = nvs_commit(handle_);
  if (set != ESP_OK || commit != ESP_OK) {
    ESP_LOGE(TAG, "Saving HomeKey reader data failed: %s / %s", esp_err_to_name(set), esp_err_to_name(commit));
  } else {
    ESP_LOGD(TAG, "HomeKey reader data saved (%d bytes)", (int) buf.size());
  }
}

void HKCredentialStore::provision_identity(const ddk::ReaderIdentity &identity) {
  // Apple Home may send a new reader key; the newest one wins (as with HK-HomeKit-Lib)
  if (!identity_.private_key.empty())
    ESP_LOGI(TAG, "Replacing the HomeKey reader key");
  identity_ = identity;
}

bool HKCredentialStore::add_issuer(const std::vector<uint8_t> &id, const uint8_t *public_key, size_t len) {
  for (const auto &i : issuers_)
    if (i.id == id)
      return false;
  ddk::Issuer issuer;
  issuer.id = id;
  issuer.public_key.assign(public_key, public_key + len);
  issuers_.push_back(std::move(issuer));
  return true;
}

bool HKCredentialStore::remove_issuer(const std::vector<uint8_t> &id) {
  auto before = issuers_.size();
  issuers_.erase(std::remove_if(issuers_.begin(), issuers_.end(), [&id](const ddk::Issuer &i) { return i.id == id; }),
                 issuers_.end());
  return issuers_.size() != before;
}

void HKCredentialStore::erase_reader_key() {
  identity_ = {};
  save();
}

void HKCredentialStore::erase_all() {
  identity_ = {};
  issuers_.clear();
  nvs_erase_key(handle_, NVS_KEY_READER_DATA);
  nvs_commit(handle_);
}

}  // namespace homekit
}  // namespace esphome
#endif
