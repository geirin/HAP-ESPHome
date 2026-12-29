#pragma once
// Minimal MessagePack reader/writer for the HomeKey data kept in NVS.
// Covers what nlohmann::json::to_msgpack() wrote for HK-HomeKit-Lib (maps with string keys,
// byte vectors as arrays of small integers, unsigned integers), plus bin for byte strings.
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace esphome {
namespace homekit {
namespace msgpack {

struct Value {
  enum Type { NIL, BOOL, UINT, INT, FLOAT, STR, BIN, ARRAY, MAP } type{NIL};
  uint64_t u{0};
  int64_t i{0};
  std::string s;
  std::vector<uint8_t> bin;
  std::vector<Value> arr;
  std::vector<std::pair<std::string, Value>> map;

  const Value *get(const std::string &key) const {
    if (type != MAP)
      return nullptr;
    for (const auto &kv : map)
      if (kv.first == key)
        return &kv.second;
    return nullptr;
  }
  /// Byte string from bin, or from an array of integers 0..255 (nlohmann's encoding of
  /// std::vector<uint8_t>); empty otherwise.
  std::vector<uint8_t> bytes() const {
    if (type == BIN)
      return bin;
    std::vector<uint8_t> out;
    if (type != ARRAY)
      return out;
    out.reserve(arr.size());
    for (const auto &v : arr) {
      if (v.type == UINT && v.u <= 0xFF) {
        out.push_back(static_cast<uint8_t>(v.u));
      } else if (v.type == INT && v.i >= 0 && v.i <= 0xFF) {
        out.push_back(static_cast<uint8_t>(v.i));
      } else {
        return {};
      }
    }
    return out;
  }
  uint64_t as_uint(uint64_t def = 0) const {
    if (type == UINT)
      return u;
    if (type == INT && i >= 0)
      return static_cast<uint64_t>(i);
    return def;
  }
};

class Reader {
 public:
  Reader(const uint8_t *data, size_t len) : p_(data), end_(data + len) {}
  /// Parses one value; false on malformed or truncated input.
  bool read(Value &out) { return read_(out, 0) && p_ == end_; }

 private:
  static constexpr int MAX_DEPTH = 8;
  const uint8_t *p_;
  const uint8_t *end_;

  bool take_(size_t n, const uint8_t *&q) {
    if (static_cast<size_t>(end_ - p_) < n)
      return false;
    q = p_;
    p_ += n;
    return true;
  }
  bool be_(size_t n, uint64_t &v) {
    const uint8_t *q;
    if (!take_(n, q))
      return false;
    v = 0;
    for (size_t k = 0; k < n; k++)
      v = (v << 8) | q[k];
    return true;
  }
  bool raw_(size_t n, std::string *s, std::vector<uint8_t> *b) {
    const uint8_t *q;
    if (!take_(n, q))
      return false;
    if (s)
      s->assign(reinterpret_cast<const char *>(q), n);
    if (b)
      b->assign(q, q + n);
    return true;
  }
  bool items_(Value &out, uint64_t n, int depth) {
    if (n > static_cast<uint64_t>(end_ - p_))  // every item takes at least one byte
      return false;
    out.type = Value::ARRAY;
    out.arr.resize(n);
    for (auto &v : out.arr)
      if (!read_(v, depth + 1))
        return false;
    return true;
  }
  bool pairs_(Value &out, uint64_t n, int depth) {
    if (n > static_cast<uint64_t>(end_ - p_) / 2)
      return false;
    out.type = Value::MAP;
    out.map.resize(n);
    for (auto &kv : out.map) {
      Value key;
      if (!read_(key, depth + 1) || key.type != Value::STR)
        return false;
      kv.first = std::move(key.s);
      if (!read_(kv.second, depth + 1))
        return false;
    }
    return true;
  }
  bool read_(Value &out, int depth) {
    if (depth > MAX_DEPTH)
      return false;
    const uint8_t *q;
    if (!take_(1, q))
      return false;
    const uint8_t t = *q;
    uint64_t n = 0;
    if (t <= 0x7F) {
      out.type = Value::UINT;
      out.u = t;
      return true;
    }
    if (t >= 0xE0) {
      out.type = Value::INT;
      out.i = static_cast<int8_t>(t);
      return true;
    }
    if ((t & 0xF0) == 0x80)
      return pairs_(out, t & 0x0F, depth);
    if ((t & 0xF0) == 0x90)
      return items_(out, t & 0x0F, depth);
    if ((t & 0xE0) == 0xA0) {
      out.type = Value::STR;
      return raw_(t & 0x1F, &out.s, nullptr);
    }
    switch (t) {
      case 0xC0:
        out.type = Value::NIL;
        return true;
      case 0xC2:
      case 0xC3:
        out.type = Value::BOOL;
        out.u = t & 1;
        return true;
      case 0xC4:
      case 0xC5:
      case 0xC6:
        out.type = Value::BIN;
        return be_(size_t{1} << (t - 0xC4), n) && raw_(n, nullptr, &out.bin);
      case 0xCA:
      case 0xCB:
        out.type = Value::FLOAT;  // not used by HomeKey data; skipped
        return take_(t == 0xCA ? 4 : 8, q);
      case 0xCC:
      case 0xCD:
      case 0xCE:
      case 0xCF:
        out.type = Value::UINT;
        return be_(size_t{1} << (t - 0xCC), out.u);
      case 0xD0:
      case 0xD1:
      case 0xD2:
      case 0xD3: {
        const size_t len = size_t{1} << (t - 0xD0);
        if (!be_(len, n))
          return false;
        out.type = Value::INT;
        if (len < 8 && (n >> (len * 8 - 1)) & 1)
          n |= ~uint64_t{0} << (len * 8);  // sign-extend
        out.i = static_cast<int64_t>(n);
        return true;
      }
      case 0xD9:
      case 0xDA:
      case 0xDB:
        out.type = Value::STR;
        return be_(size_t{1} << (t - 0xD9), n) && raw_(n, &out.s, nullptr);
      case 0xDC:
      case 0xDD:
        return be_(t == 0xDC ? 2 : 4, n) && items_(out, n, depth);
      case 0xDE:
      case 0xDF:
        return be_(t == 0xDE ? 2 : 4, n) && pairs_(out, n, depth);
      default:
        return false;  // ext types and reserved bytes
    }
  }
};

class Writer {
 public:
  std::vector<uint8_t> buf;

  void map(size_t n) { header_(n, 0x80, 0xDE, 0xDF); }
  void array(size_t n) { header_(n, 0x90, 0xDC, 0xDD); }
  void str(const std::string &s) {
    const size_t n = s.size();
    if (n <= 31) {
      buf.push_back(0xA0 | n);
    } else if (n <= 0xFF) {
      buf.push_back(0xD9);
      be_(n, 1);
    } else if (n <= 0xFFFF) {
      buf.push_back(0xDA);
      be_(n, 2);
    } else {
      buf.push_back(0xDB);
      be_(n, 4);
    }
    buf.insert(buf.end(), s.begin(), s.end());
  }
  void uint(uint64_t v) {
    if (v <= 0x7F) {
      buf.push_back(static_cast<uint8_t>(v));
    } else if (v <= 0xFF) {
      buf.push_back(0xCC);
      be_(v, 1);
    } else if (v <= 0xFFFF) {
      buf.push_back(0xCD);
      be_(v, 2);
    } else if (v <= 0xFFFFFFFF) {
      buf.push_back(0xCE);
      be_(v, 4);
    } else {
      buf.push_back(0xCF);
      be_(v, 8);
    }
  }
  /// Byte vector as an array of integers, as nlohmann wrote it (readable by earlier firmware)
  void bytes(const std::vector<uint8_t> &b) {
    array(b.size());
    for (uint8_t x : b)
      uint(x);
  }

 private:
  void be_(uint64_t v, size_t n) {
    for (size_t k = n; k-- > 0;)
      buf.push_back(static_cast<uint8_t>(v >> (k * 8)));
  }
  void header_(size_t n, uint8_t fix, uint8_t t16, uint8_t t32) {
    if (n <= 15) {
      buf.push_back(fix | n);
    } else if (n <= 0xFFFF) {
      buf.push_back(t16);
      be_(n, 2);
    } else {
      buf.push_back(t32);
      be_(n, 4);
    }
  }
};

}  // namespace msgpack
}  // namespace homekit
}  // namespace esphome
