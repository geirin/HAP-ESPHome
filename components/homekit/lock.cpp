#include <esphome/core/defines.h>
#ifdef USE_LOCK
#include "lock.h"
#if __has_include(<esphome/core/alloc_helpers.h>)
#include <esphome/core/alloc_helpers.h>  // format_hex_pretty()
#endif
#include <algorithm>
#include <iomanip>
#include <map>
#include <sstream>
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#ifdef USE_HOMEKEY
#include <ddk/homekey/ProfileFactory.h>
#include <ddk/session/AuthOutcome.h>
#include <ddk/session/Profile.h>
#include "hk_msgpack.h"
#endif

namespace esphome {
namespace homekit {

#ifndef LOG
#define LOG(x, format, ...) \
  ESP_LOG##x(TAG, "%s > " format, __FUNCTION__ __VA_OPT__(, ) __VA_ARGS__)
#endif

namespace hk_compat {
inline std::string bufToHexString(const uint8_t *buf, size_t len,
                                  bool ignoreLevel = false) {
  return format_hex_pretty(buf, len);
}
inline std::vector<uint8_t> getHashIdentifier(const uint8_t *key, size_t len,
                                              bool sha256) {
  std::vector<uint8_t> hashable;
  if (sha256) {
    const std::string prefix = "key-identifier";
    hashable.insert(hashable.begin(), prefix.begin(), prefix.end());
  }
  hashable.insert(hashable.end(), key, key + len);
  uint8_t hash[32];
  if (sha256) {
    mbedtls_sha256(hashable.data(), hashable.size(), hash, 0);
  } else {
    mbedtls_sha1(hashable.data(), hashable.size(), hash);
  }
  return std::vector<uint8_t>{hash, hash + (sha256 ? 8 : 6)};
}
}  // namespace hk_compat
#ifdef USE_HOMEKEY
HKCredentialStore LockEntity::hkStore;
nvs_handle LockEntity::savedHKdata;
homekey_reader::HomeKeyReader *LockEntity::nfc_ctx = nullptr;
std::map<std::string, std::vector<uint8_t>> LockEntity::controllerIssuers;
std::recursive_mutex LockEntity::readerDataMutex;
int LockEntity::lastFlow = ddk::kFlowFailed;
uint32_t LockEntity::lastDurationMs = 0;
ddk::NfcChannel::Callback LockEntity::hkExchange = [](std::vector<uint8_t> &send, std::vector<uint8_t> &recv) -> bool {
  const uint32_t t = millis();
  const bool res = nfc_ctx->exchange_apdu(send, recv);
  nfcMs += millis() - t;
  return res;
};
std::unique_ptr<ddk::Session> LockEntity::preparedSession;
std::atomic<bool> LockEntity::preparedStale{false};
uint32_t LockEntity::nfcMs = 0;
uint32_t LockEntity::successCount = 0;
uint32_t LockEntity::failCount = 0;

static constexpr const char *NVS_KEY_CONTROLLERS = "CTRLISSUERS";
// First 8 bytes of the ECP frame for HomeKey; the reader group identifier and a CRC16-A follow
static const uint8_t ECP_HEADER[] = {0x6A, 0x02, 0xCB, 0x02, 0x06, 0x02, 0x11, 0x00};
// SELECT of the HomeKey applet (AID A0 00 00 08 58 01 01)
static const std::vector<uint8_t> SELECT_HOMEKEY_APPLET = {0x00, 0xA4, 0x04, 0x00, 0x07, 0xA0, 0x00,
                                                         0x00, 0x08, 0x58, 0x01, 0x01, 0x00};

static void crc16a(const unsigned char *data, unsigned int size, unsigned char *result) {
  unsigned short w_crc = 0x6363;
  for (unsigned int i = 0; i < size; ++i) {
    unsigned char byte = data[i];
    byte = (byte ^ (w_crc & 0x00FF));
    byte = ((byte ^ (byte << 4)) & 0xFF);
    w_crc = ((w_crc >> 8) ^ (byte << 8) ^ (byte << 3) ^ (byte >> 4)) & 0xFFFF;
  }
  result[0] = static_cast<unsigned char>(w_crc & 0xFF);
  result[1] = static_cast<unsigned char>((w_crc >> 8) & 0xFF);
}

void LockEntity::load_controller_map() {
  controllerIssuers.clear();
  size_t len = 0;
  if (nvs_get_blob(savedHKdata, NVS_KEY_CONTROLLERS, NULL, &len) != ESP_OK || len == 0) {
    return;
  }
  std::vector<uint8_t> buf(len);
  if (nvs_get_blob(savedHKdata, NVS_KEY_CONTROLLERS, buf.data(), &len) != ESP_OK) {
    return;
  }
  msgpack::Value data;
  if (!msgpack::Reader(buf.data(), buf.size()).read(data) || data.type != msgpack::Value::MAP) {
    LOG(W, "Controller map in NVS is invalid; ignoring it");
    return;
  }
  for (const auto &kv : data.map) {
    std::vector<uint8_t> issuer = kv.second.bytes();
    if (!issuer.empty()) {
      controllerIssuers[kv.first] = issuer;
    }
  }
  LOG(D, "Loaded %d controller-issuer mappings", (int) controllerIssuers.size());
}

void LockEntity::save_controller_map() {
  msgpack::Writer w;  // same layout nlohmann::json wrote: map of controller id -> byte array
  w.map(controllerIssuers.size());
  for (const auto &[ctrl_id, issuer] : controllerIssuers) {
    w.str(ctrl_id);
    w.bytes(issuer);
  }
  nvs_set_blob(savedHKdata, NVS_KEY_CONTROLLERS, w.buf.data(), w.buf.size());
  nvs_commit(savedHKdata);
}

void LockEntity::update_ecp() {
  preparedStale = true;  // reader identifier may have changed
  if (nfc_ctx == nullptr) {
    return;
  }
  std::vector<uint8_t> frame(ECP_HEADER, ECP_HEADER + sizeof(ECP_HEADER));
  frame.resize(18, 0x00);
  const auto &gid = hkStore.reader_identity().group_identifier;
  if (gid.size() == 8) {
    std::copy(gid.begin(), gid.end(), frame.begin() + 8);
  }
  crc16a(frame.data(), 16, frame.data() + 16);
  nfc_ctx->set_ecp_frame(frame);
}
int LockEntity::nfcAccess_write(hap_write_data_t write_data[], int count,
                                void *serv_priv, void *write_priv) {
  LockEntity *parent = (LockEntity *)serv_priv;
  {
    std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
    const auto &id = hkStore.reader_identity();
    LOG(I, "READER PUBLIC KEY: %s", hk_compat::bufToHexString(id.public_key.data(), id.public_key.size()).c_str());
    LOG(I, "READER GROUP IDENTIFIER: %s",
        hk_compat::bufToHexString(id.group_identifier.data(), id.group_identifier.size()).c_str());
    LOG(I, "READER UNIQUE IDENTIFIER: %s",
        hk_compat::bufToHexString(id.sub_identifier.data(), id.sub_identifier.size()).c_str());
  }
  int i, ret = HAP_SUCCESS;
  hap_write_data_t *write;
  for (i = 0; i < count; i++) {
    write = &write_data[i];
    /* Setting a default error value */
    *(write->status) = HAP_STATUS_VAL_INVALID;
    if (!strcmp(hap_char_get_type_uuid(write->hc),
                HAP_CHAR_UUID_NFC_ACCESS_CONTROL_POINT)) {
      hap_tlv8_val_t buf = write->val.t;
      auto tlv_rx_data = std::vector<uint8_t>(buf.buf, buf.buf + buf.buflen);
      // The provisioning data can contain the reader's private key, so only its size is logged
      ESP_LOGD(TAG, "NFC Access Control Point write: %d bytes", (int) tlv_rx_data.size());
      std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
      HK_HomeKit ctx(hkStore, []() { hkStore.erase_reader_key(); }, tlv_rx_data);
      auto result = ctx.processResult();
      if (result.size() > sizeof(parent->tlv8_data)) {
        LOG(E, "HomeKey response too large (%d bytes)", (int) result.size());
        *(write->status) = HAP_STATUS_RES_BUSY;
        continue;
      }
      memcpy(parent->tlv8_data, result.data(), result.size());
      // the reader group identifier may have changed; the ECP frame must follow it
      update_ecp();
      hap_val_t new_val;
      new_val.t.buf = parent->tlv8_data;
      new_val.t.buflen = result.size();
      hap_char_update_val(write->hc, &new_val);
      *(write->status) = HAP_STATUS_SUCCESS;
    } else {
      *(write->status) = HAP_STATUS_RES_ABSENT;
    }
  }
  return ret;
}

void LockEntity::hap_event_handler(hap_event_t event, void *data) {
  std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
  if (event == HAP_EVENT_CTRL_PAIRED) {
    // a controller was added or modified: make sure its key is a HomeKey issuer
    char *ctrl_id = (char *)data;
    hap_ctrl_data_t *ctrl = hap_get_controller_data(ctrl_id);
    if (ctrl == nullptr || !ctrl->valid) {
      return;
    }
    std::vector<uint8_t> id = hk_compat::getHashIdentifier(ctrl->info.ltpk, 32, true);
    LOG(D, "Controller paired - issuer id: %s", hk_compat::bufToHexString(id.data(), 8).c_str());
    if (hkStore.add_issuer(id, ctrl->info.ltpk, 32)) {
      LOG(I, "Adding HomeKey issuer %s", hk_compat::bufToHexString(id.data(), 8).c_str());
      hkStore.save();
    }
    controllerIssuers[std::string(ctrl_id)] = id;
    save_controller_map();
  } else if (event == HAP_EVENT_CTRL_UNPAIRED) {
    if (hap_get_paired_controller_count() == 0) {
      // removed from Apple Home: forget all HomeKey data
      LOG(I, "Last controller removed; erasing HomeKey reader data");
      hkStore.erase_all();
      nvs_erase_key(savedHKdata, NVS_KEY_CONTROLLERS);
      nvs_commit(savedHKdata);
      controllerIssuers.clear();
      update_ecp();
      return;
    }
    // one user was removed from the home: remove the matching issuer and its endpoints
    std::string ctrl_id((char *)data);
    auto it = controllerIssuers.find(ctrl_id);
    if (it == controllerIssuers.end()) {
      LOG(W, "Removed controller %s is unknown; its HomeKey issuer (if any) is kept", ctrl_id.c_str());
      return;
    }
    std::vector<uint8_t> issuer_id = it->second;
    controllerIssuers.erase(it);
    save_controller_map();
    for (const auto &[other_id, other_issuer] : controllerIssuers) {
      if (other_issuer == issuer_id) {
        return;  // still used by another controller entry
      }
    }
    if (hkStore.remove_issuer(issuer_id)) {
      LOG(I, "Removed HomeKey issuer %s", hk_compat::bufToHexString(issuer_id.data(), 8).c_str());
      hkStore.save();
    }
  }
}
#endif

void LockEntity::on_lock_update(lock::Lock *obj) {
  ESP_LOGD("on_lock_update", "%s state: %s", hap_entity_name(obj).c_str(),
           LOG_STR_ARG(lock_state_to_string(obj->state)));
  hap_acc_t *acc = hap_acc_get_by_aid(
      hap_get_unique_aid(std::to_string(hap_entity_hash(obj)).c_str()));
  hap_serv_t *hs = hap_acc_get_serv_by_uuid(acc, HAP_SERV_UUID_LOCK_MECHANISM);
  hap_char_t *current_state =
      hap_serv_get_char_by_uuid(hs, HAP_CHAR_UUID_LOCK_CURRENT_STATE);
  hap_char_t *target_state =
      hap_serv_get_char_by_uuid(hs, HAP_CHAR_UUID_LOCK_TARGET_STATE);
  hap_val_t c;
  hap_val_t t;
  if (obj->state == lock::LockState::LOCK_STATE_LOCKED ||
      obj->state == lock::LockState::LOCK_STATE_UNLOCKED) {
    c.i = obj->state % 2;
    t.i = obj->state % 2;
    hap_char_update_val(current_state, &c);
    hap_char_update_val(target_state, &t);
  } else if (obj->state == lock::LockState::LOCK_STATE_LOCKING ||
             obj->state == lock::LockState::LOCK_STATE_UNLOCKING) {
    t.i = (obj->state % 5) % 3;
    hap_char_update_val(target_state, &t);
  } else if (obj->state == lock::LockState::LOCK_STATE_JAMMED) {
    c.i = 2;  // HomeKit Lock Current State: 0 unsecured, 1 secured, 2 jammed, 3 unknown
    hap_char_update_val(current_state, &c);
  }
  return;
}

void LockEntity::revert_target_to_current() {
  if (ptrToLock->state == lock::LockState::LOCK_STATE_LOCKED ||
      ptrToLock->state == lock::LockState::LOCK_STATE_UNLOCKED) {
    on_lock_update(ptrToLock);  // sets target and current to the actual state
    return;
  }
  // state unknown: make the target match what HomeKit currently shows
  hap_acc_t *acc = hap_acc_get_by_aid(
      hap_get_unique_aid(std::to_string(hap_entity_hash(ptrToLock)).c_str()));
  hap_serv_t *hs = hap_acc_get_serv_by_uuid(acc, HAP_SERV_UUID_LOCK_MECHANISM);
  hap_char_t *current_state = hap_serv_get_char_by_uuid(hs, HAP_CHAR_UUID_LOCK_CURRENT_STATE);
  hap_char_t *target_state = hap_serv_get_char_by_uuid(hs, HAP_CHAR_UUID_LOCK_TARGET_STATE);
  const hap_val_t *c = hap_char_get_val(current_state);
  if (c != nullptr && (c->i == 0 || c->i == 1)) {
    hap_val_t t;
    t.i = c->i;
    hap_char_update_val(target_state, &t);
  }
}

int LockEntity::lock_write(hap_write_data_t write_data[], int count,
                           void *serv_priv, void *write_priv) {
  // Runs in the HomeKit task. Only record the request here; HAPAccessory::loop() passes it to
  // the ESPHome lock in the main loop, as ESPHome components are not thread-safe.
  LockEntity *parent = (LockEntity *)serv_priv;
  int i, ret = HAP_SUCCESS;
  hap_write_data_t *write;
  for (i = 0; i < count; i++) {
    write = &write_data[i];
    if (!strcmp(hap_char_get_type_uuid(write->hc),
                HAP_CHAR_UUID_LOCK_TARGET_STATE)) {
      ESP_LOGD("lock_write", "Target State req: %d", write->val.i);
      // Only the target state changes now. The current state follows the real lock
      // (on_lock_update), so Apple Home shows "Locking..." until the lock confirms.
      hap_char_update_val(write->hc, &(write->val));
      parent->pendingTarget.store(write->val.i ? 1 : 0);
      *(write->status) = HAP_STATUS_SUCCESS;
    } else {
      *(write->status) = HAP_STATUS_RES_ABSENT;
    }
  }
  return ret;
}

#ifdef USE_HOMEKEY
bool LockEntity::reader_provisioned() {
  const auto &id = hkStore.reader_identity();
  return id.group_identifier.size() == 8 && !id.sub_identifier.empty() && !id.private_key.empty();
}

void LockEntity::prepare_session() {
  std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
  preparedStale = false;
  preparedSession.reset();
  // the constructor makes the reader's ephemeral key and copies the reader identifier
  preparedSession.reset(new ddk::Session(std::make_shared<ddk::NfcChannel>(hkExchange), hkStore));
}
#endif

void LockEntity::loop() {
#ifdef USE_HOMEKEY
  if (nfc_ctx != nullptr && (!preparedSession || preparedStale)) {
    std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
    if (reader_provisioned()) {
      prepare_session();
    } else if (preparedSession) {
      preparedSession.reset();
    }
  }
#endif
  int target = pendingTarget.exchange(-1);
  if (target == 0 || target == 1) {
    requestedTarget = target;
    requestedAt = millis();
    target == 1 ? ptrToLock->lock() : ptrToLock->unlock();
  }
  // A Locking/Unlocking that never ends (started elsewhere, e.g. a Home Assistant automation, and
  // the lock gave up without reporting a new state): show the last confirmed state in Apple Home.
  const bool in_transition = ptrToLock->state == lock::LockState::LOCK_STATE_LOCKING ||
                             ptrToLock->state == lock::LockState::LOCK_STATE_UNLOCKING;
  if (!in_transition) {
    transitionSince = 0;
  } else if (transitionSince == 0) {
    transitionSince = millis() | 1;  // never 0 while in transition
    transitionReverted = false;
  } else if (!transitionReverted && requestedTarget == -1 && millis() - transitionSince > LOCK_CONFIRM_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Lock stayed %s for %u s; showing the last confirmed state in Apple Home",
             LOG_STR_ARG(lock_state_to_string(ptrToLock->state)), (unsigned) (LOCK_CONFIRM_TIMEOUT_MS / 1000));
    transitionReverted = true;
    revert_target_to_current();
  }
  if (requestedTarget == -1) {
    return;
  }
  const bool confirmed =
      (requestedTarget == 1 && ptrToLock->state == lock::LockState::LOCK_STATE_LOCKED) ||
      (requestedTarget == 0 && ptrToLock->state == lock::LockState::LOCK_STATE_UNLOCKED);
  if (confirmed) {
    requestedTarget = -1;
  } else if (millis() - requestedAt > LOCK_CONFIRM_TIMEOUT_MS) {
    // The lock never confirmed (request refused, Home Assistant down, lock offline...).
    // Show the actual state again instead of leaving Apple Home at "Locking..." forever.
    ESP_LOGW(TAG, "Lock did not confirm %s within %u s; showing its actual state in Apple Home",
             requestedTarget == 1 ? "lock" : "unlock", (unsigned) (LOCK_CONFIRM_TIMEOUT_MS / 1000));
    requestedTarget = -1;
    revert_target_to_current();
  }
}

int LockEntity::acc_identify(hap_acc_t *ha) {
  ESP_LOGI(TAG, "Accessory identified");
  return HAP_SUCCESS;
}

LockEntity::LockEntity(lock::Lock *lockPtr)
    : HAPEntity({{MODEL, "HAP-LOCK"}}), ptrToLock(lockPtr) {
#ifdef USE_HOMEKEY
  auto t = nvs_open("HK_DATA", NVS_READWRITE, &savedHKdata);
  LOG(D, "NVS_OPEN: %s", esp_err_to_name(t));
  {
    std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
    hkStore.begin(savedHKdata);
    const auto &id = hkStore.reader_identity();
    LOG(D, "READER GROUP IDENTIFIER: %s",
        hk_compat::bufToHexString(id.group_identifier.data(), id.group_identifier.size()).c_str());
    LOG(D, "ISSUERS COUNT: %d", (int) hkStore.issuer_list().size());
  }
  load_controller_map();
#endif
}
std::string intToFinishString(HKFinish d) {
  switch (d) {
  case TAN:
    return "TAN";
    break;
  case GOLD:
    return "GOLD";
    break;
  case SILVER:
    return "SILVER";
    break;
  case BLACK:
    return "BLACK";
    break;
  default:
    return "UNKNOWN";
    break;
  }
}

#ifdef USE_HOMEKEY
std::string hex_representation(const std::vector<uint8_t> &v) {
  std::string hex_tmp;
  for (auto x : v) {
    std::ostringstream oss;
    oss << std::hex << std::setw(2) << std::setfill('0') << (unsigned)x;
    hex_tmp += oss.str();
  }
  return hex_tmp;
}
void LockEntity::register_onhk_trigger(HKAuthTrigger *trig) {
  triggers_onhk_.push_back(trig);
}
void LockEntity::register_onhkfail_trigger(HKFailTrigger *trig) {
  triggers_onhk_fail_.push_back(trig);
}
void LockEntity::set_hk_hw_finish(HKFinish color) {
  ESP_LOGI(TAG, "SELECTED HK FINISH: %s", intToFinishString(color).c_str());
  hap_tlv8_val_t tlvData = {.buf = hk_color_vals[color].data(),
                            .buflen = hk_color_vals[color].size()};
  hkFinishTlvData = std::make_unique<hap_tlv8_val_t>(tlvData);
}
size_t LockEntity::hk_issuer_count() {
  std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
  return hkStore.issuer_list().size();
}

size_t LockEntity::hk_endpoint_count() {
  std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
  size_t count = 0;
  for (const auto &issuer : hkStore.issuer_list()) {
    count += issuer.endpoints.size();
  }
  return count;
}

std::string LockEntity::hk_reader_gid() {
  std::lock_guard<std::recursive_mutex> guard(readerDataMutex);
  const auto &gid = hkStore.reader_identity().group_identifier;
  if (gid.empty()) {
    return "not provisioned";
  }
  return hex_representation(gid);
}

int LockEntity::hk_paired_controllers() { return hap_get_paired_controller_count(); }

const char *LockEntity::hk_last_flow() {
  switch (lastFlow) {
    case ddk::kFlowFAST:
      return "fast";
    case ddk::kFlowSTANDARD:
      return "standard";
    case ddk::kFlowATTESTATION:
      return "attestation";
    default:
      return "failed";
  }
}

void LockEntity::set_nfc_ctx(homekey_reader::HomeKeyReader *ctx) {
  nfc_ctx = ctx;
  update_ecp();
  ctx->set_target_handler([this]() { this->run_homekey(); });
}

void LockEntity::run_homekey() {
  std::vector<uint8_t> versions;
  if (!nfc_ctx->exchange_apdu(SELECT_HOMEKEY_APPLET, versions) || versions.size() < 2) {
    ESP_LOGD(TAG, "Target is probably not HomeKey");
    return;
  }
  ESP_LOGD(TAG, "HK SUPPORTED VERSIONS: %s", format_hex_pretty(versions).c_str());
  if (versions[versions.size() - 2] != 0x90 || versions[versions.size() - 1] != 0x00) {
    ESP_LOGW(TAG, "HomeKey applet not available on target (SW %02X%02X)", versions[versions.size() - 2],
             versions[versions.size() - 1]);
    lastFlow = ddk::kFlowFailed;
    lastDurationMs = 0;
    failCount++;
    for (auto &&t : triggers_onhk_fail_) {
      t->process();
    }
    return;
  }
  const uint32_t start = millis();
  std::unique_lock<std::recursive_mutex> guard(readerDataMutex);
  if (!reader_provisioned()) {
    guard.unlock();
    ESP_LOGW(TAG, "HomeKey tap, but the reader is not provisioned by Apple Home yet");
    lastFlow = ddk::kFlowFailed;
    lastDurationMs = 0;
    failCount++;
    for (auto &&t : triggers_onhk_fail_) {
      t->process();
    }
    return;
  }
  uint32_t init_ms = 0;  // ephemeral key made during the tap (0 if it was prepared in advance)
  if (!preparedSession || preparedStale) {
    prepare_session();
    init_ms = millis() - start;
  }
  std::unique_ptr<ddk::Session> session = std::move(preparedSession);  // one tap only
  // DigitalDoorKey does not report which flow was used; tell from what changed: a new endpoint
  // means attestation, a new persistent key means standard, neither means fast
  std::map<std::vector<uint8_t>, std::vector<uint8_t>> persistent_before;
  for (const auto &issuer : hkStore.issuer_list()) {
    for (const auto &e : issuer.endpoints) {
      persistent_before[e.id] = e.persistent_key;
    }
  }
  nfcMs = 0;
  auto profile = ddk::homekey::make_profile();
  ddk::AuthOutcome outcome;
  if (profile->validate_select(*session, ddk::span<const uint8_t>(versions.data(), versions.size())) ==
      ddk::FailureReason::None) {
    auto state = ddk::FlowState::Selected;
    for (int steps = 0; steps < 8 && state != ddk::FlowState::Done && state != ddk::FlowState::Failed; steps++) {
      state = profile->step(*session, state);
    }
    outcome = profile->finalize(*session);
  }
  session.reset();
  const bool ok = outcome && outcome.issuer != nullptr && outcome.endpoint != nullptr;
  std::vector<uint8_t> issuer_id, endpoint_id;
  if (ok) {
    issuer_id = outcome.issuer->id;
    endpoint_id = outcome.endpoint->id;
    auto it = persistent_before.find(endpoint_id);
    if (it == persistent_before.end()) {
      lastFlow = ddk::kFlowATTESTATION;
    } else if (it->second != outcome.endpoint->persistent_key) {
      lastFlow = ddk::kFlowSTANDARD;
    } else {
      lastFlow = ddk::kFlowFAST;
    }
  } else {
    lastFlow = ddk::kFlowFailed;
  }
  guard.unlock();
  lastDurationMs = millis() - start;
  ok ? successCount++ : failCount++;
  if (ok) {
    ESP_LOGI(TAG, "HomeKey authenticated (flow %s, %u ms: ephemeral key %u, NFC %u, other %u)", hk_last_flow(),
             (unsigned) lastDurationMs, (unsigned) init_ms, (unsigned) nfcMs,
             (unsigned) (lastDurationMs - init_ms - nfcMs));
    for (auto &&t : triggers_onhk_) {
      t->process(hex_representation(issuer_id), hex_representation(endpoint_id));
    }
  } else {
    ESP_LOGW(TAG, "HomeKey authentication failed");
    for (auto &&t : triggers_onhk_fail_) {
      t->process();
    }
  }
}
#endif

void LockEntity::setup() {
  hap_acc_cfg_t acc_cfg = {
      .model = strdup(accessory_info[MODEL]),
      .manufacturer = strdup(accessory_info[MANUFACTURER]),
      .fw_rev = strdup(accessory_info[FW_REV]),
      .hw_rev = NULL,
      .pv = strdup("1.1.0"),
      .cid = HAP_CID_BRIDGE,
      .identify_routine = acc_identify,
  };
  hap_acc_t *accessory = nullptr;
  hap_serv_t *lockMechanism = nullptr;
  std::string accessory_name = hap_entity_name(ptrToLock);
  if (accessory_info[NAME] == NULL) {
    acc_cfg.name = strdup(accessory_name.c_str());
  } else {
    acc_cfg.name = strdup(accessory_info[NAME]);
  }
  if (accessory_info[SN] == NULL) {
    acc_cfg.serial_num =
        strdup(std::to_string(hap_entity_hash(ptrToLock)).c_str());
  } else {
    acc_cfg.serial_num = strdup(accessory_info[SN]);
  }
#ifdef USE_HOMEKEY
  acc_cfg.hw_finish = hkFinishTlvData.get();
#endif
  accessory = hap_acc_create(&acc_cfg);
  lockMechanism =
      hap_serv_lock_mechanism_create(ptrToLock->state, ptrToLock->state);

  ESP_LOGD(TAG, "ID HASH: %lu", hap_entity_hash(ptrToLock));
  hap_serv_set_priv(lockMechanism, this);

  /* Set the write callback for the service */
  hap_serv_set_write_cb(lockMechanism, lock_write);

  /* Add the Lock Service to the Accessory Object */
  hap_acc_add_serv(accessory, lockMechanism);
  hap_acc_add_serv(accessory, hap_serv_lock_management_create(&management, strdup("1.0.0")));

#ifdef USE_HOMEKEY
  hap_register_event_handler(hap_event_handler);
  hap_serv_t *nfcAccess = nullptr;
  nfcAccess = hap_serv_nfc_access_create(0, &management, &nfcSupportedConf);
  hap_serv_set_priv(nfcAccess, this);
  hap_serv_set_write_cb(nfcAccess, nfcAccess_write);
  hap_acc_add_serv(accessory, nfcAccess);
#endif

  /* Add the Accessory to the HomeKit Database */
  hap_add_bridged_accessory(
      accessory, hap_get_unique_aid(
                     std::to_string(hap_entity_hash(ptrToLock)).c_str()));
  if (!ptrToLock->is_internal())
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 4, 0)
    ptrToLock->add_on_state_callback([this](lock::LockState /* state */) {
      LockEntity::on_lock_update(ptrToLock);
    });
#else
    ptrToLock->add_on_state_callback(
        [this]() { LockEntity::on_lock_update(ptrToLock); });
#endif

  ESP_LOGI(TAG, "Lock '%s' linked to HomeKit", accessory_name.c_str());
}
} // namespace homekit
} // namespace esphome
#endif
