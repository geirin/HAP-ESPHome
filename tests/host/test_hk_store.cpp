// Host test for the HomeKey reader data kept in NVS (components/homekit/hk_store.*).
// The layout must stay the one HK-HomeKit-Lib wrote, so readers keep their keys across updates
// (and after going back to older firmware). Run with tests/host/run.sh.
#include "hk_store.h"
#include "hk_msgpack.h"
#include "fixture_readerdata.h"
#include <cstdio>
#include <random>

using esphome::homekit::HKCredentialStore;

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
      failures++;                                                      \
    }                                                                  \
  } while (0)

static const std::vector<uint8_t> FIXTURE(HK_LIB_READERDATA, HK_LIB_READERDATA + sizeof(HK_LIB_READERDATA));

static void test_reads_hk_lib_data() {
  ddk::ReaderIdentity id;
  std::vector<ddk::Issuer> issuers;
  CHECK(HKCredentialStore::decode(FIXTURE.data(), FIXTURE.size(), id, issuers));
  CHECK(id.private_key.size() == 32);
  CHECK(id.public_key.size() == 65);
  CHECK(id.public_key_x.size() == 32);
  CHECK(id.group_identifier.size() == 8);
  CHECK(id.sub_identifier.size() == 8);
  CHECK(issuers.size() == 2);
  if (issuers.size() == 2) {
    CHECK(issuers[0].id.size() == 8);
    CHECK(issuers[0].public_key.size() == 32);
    CHECK(issuers[0].endpoints.size() == 3);
    CHECK(issuers[1].endpoints.size() == 1);
    if (issuers[0].endpoints.size() == 3) {
      const auto &e = issuers[0].endpoints[1];
      CHECK(e.id.size() == 6);
      CHECK(e.public_key.size() == 65);
      CHECK(e.public_key_x.size() == 32);
      CHECK(e.persistent_key.size() == 32);
      CHECK(e.used_at == 1700001000u);
      CHECK(e.counter == 7);
      CHECK(static_cast<int>(e.key_type) == 2);
      CHECK(issuers[0].endpoints[2].persistent_key.empty());  // endpoint that never did a standard flow
    }
  }
}

static void test_writes_hk_lib_layout() {
  ddk::ReaderIdentity id;
  std::vector<ddk::Issuer> issuers;
  HKCredentialStore::decode(FIXTURE.data(), FIXTURE.size(), id, issuers);
  // byte for byte what HK-HomeKit-Lib wrote, so older firmware reads it unchanged
  CHECK(HKCredentialStore::encode(id, issuers) == FIXTURE);
}

static void test_store_round_trip() {
  fake_nvs().clear();
  fake_nvs()["READERDATA"] = FIXTURE;
  HKCredentialStore store;
  store.begin(1);
  CHECK(store.issuer_list().size() == 2);
  const uint8_t ltpk[32] = {1, 2, 3};
  std::vector<uint8_t> new_id{9, 9, 9, 9, 9, 9, 9, 9};
  CHECK(store.add_issuer(new_id, ltpk, sizeof(ltpk)));
  CHECK(!store.add_issuer(new_id, ltpk, sizeof(ltpk)));  // no duplicates
  store.save();
  HKCredentialStore reloaded;
  reloaded.begin(1);
  CHECK(reloaded.issuer_list().size() == 3);
  CHECK(reloaded.reader_identity().group_identifier == store.reader_identity().group_identifier);
  CHECK(reloaded.remove_issuer(new_id));
  CHECK(!reloaded.remove_issuer(new_id));
  reloaded.erase_reader_key();
  HKCredentialStore after_erase;
  after_erase.begin(1);
  CHECK(after_erase.reader_identity().private_key.empty());
  CHECK(after_erase.issuer_list().size() == 2);  // issuers survive a removed reader key
  after_erase.erase_all();
  CHECK(fake_nvs().count("READERDATA") == 0);
}

static void test_rejects_bad_data() {
  ddk::ReaderIdentity id;
  std::vector<ddk::Issuer> issuers;
  for (size_t n = 0; n < FIXTURE.size(); n++)
    CHECK(!HKCredentialStore::decode(FIXTURE.data(), n, id, issuers));  // every truncation
  std::mt19937 rng(1);
  for (int k = 0; k < 100000; k++) {  // random bytes must never crash
    std::vector<uint8_t> junk(rng() % 96);
    for (auto &b : junk)
      b = rng() & 0xFF;
    HKCredentialStore::decode(junk.data(), junk.size(), id, issuers);
  }
  std::vector<uint8_t> corrupt = FIXTURE;  // flipped bytes: decode or refuse, but no crash
  for (int k = 0; k < 20000; k++) {
    std::vector<uint8_t> c = corrupt;
    c[rng() % c.size()] ^= 1 << (rng() % 8);
    HKCredentialStore::decode(c.data(), c.size(), id, issuers);
  }
}

int main() {
  test_reads_hk_lib_data();
  test_writes_hk_lib_layout();
  test_store_round_trip();
  test_rejects_bad_data();
  std::printf(failures == 0 ? "hk_store: all tests passed\n" : "hk_store: %d failures\n", failures);
  return failures == 0 ? 0 : 1;
}
