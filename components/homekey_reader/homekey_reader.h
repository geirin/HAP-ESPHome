#pragma once

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace esphome::homekey_reader {

/// Interface implemented by NFC reader components that can run a HomeKey transaction.
///
/// The reader calls the target handler when an ISO-DEP (ISO 14443-4) target has been
/// activated. The handler then talks to the target with exchange_apdu(). When the handler
/// returns, the reader waits until the target has left the field before it polls again,
/// so one tap gives one transaction.
class HomeKeyReader {
 public:
  using TargetHandler = std::function<void()>;

  virtual ~HomeKeyReader() = default;

  /// Sets the Enhanced Contactless Polling (ECP) frame: 16 bytes followed by a CRC16-A,
  /// 18 bytes in total. An empty frame disables ECP. May be called at any time; the
  /// reader applies it before its next polling cycle.
  virtual void set_ecp_frame(const std::vector<uint8_t> &frame) = 0;

  /// Sends one command APDU to the active target and returns the response APDU,
  /// including the status word. Only valid while the target handler is running.
  virtual bool exchange_apdu(const std::vector<uint8_t> &command, std::vector<uint8_t> &response) = 0;

  /// False while the reader is not working (not found, not responding, being reinitialised).
  virtual bool reader_healthy() const { return true; }

  /// How often the reader had to recover (reinitialise the NFC controller) since start-up.
  virtual uint32_t recovery_count() const { return 0; }

  /// Why the last recovery happened (empty if none).
  virtual const char *last_recovery_reason() const { return ""; }

  /// How often the reader and the NFC controller fell out of step and got back in step without a recovery.
  virtual uint32_t resync_count() const { return 0; }

  /// Registers the function that runs a transaction with a newly activated ISO-DEP target.
  void set_target_handler(TargetHandler handler) { this->target_handler_ = std::move(handler); }

 protected:
  TargetHandler target_handler_;
};

}  // namespace esphome::homekey_reader
