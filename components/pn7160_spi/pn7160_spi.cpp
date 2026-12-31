#include "pn7160_spi.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <array>

namespace esphome::pn7160_spi {

ESPHOME_LOG_TAG(TAG, "pn7160_spi");

void PN7160Spi::setup() {
  this->spi_setup();
  PN7160::setup();
}

uint8_t PN7160Spi::read_nfcc(nfc::NciMessage &rx, const uint16_t timeout) {
  if (this->wait_for_irq_(timeout) != nfc::STATUS_OK) {
    ESP_LOGW(TAG, "read_nfcc_() timeout waiting for IRQ");
    return nfc::STATUS_FAILED;
  }

  rx.reset();
  this->enable();
  this->write_byte(TDD_SPI_READ);  // send "transfer direction detector"
  this->read_array(rx.get_message().data(), nfc::NCI_PKT_HEADER_SIZE);

  const uint8_t length = rx.get_payload_size();
  rx.set_payload_size(length);
  if (length > 0) {
    this->read_array(rx.get_message().data() + nfc::NCI_PKT_HEADER_SIZE, length);
  }
  this->disable();
  this->trace_bus_(false, true, 0, std::span<const uint8_t>(rx.get_message().data(), rx.get_message().size()));
  // IRQ normally drops at the end of the read. If another message is queued it rises again at once, and the short
  // low pulse may be missed; that means more data is waiting, not that this read failed (UM11495, 6.3.4).
  if (this->wait_for_irq_(pn71xx::NFCC_IRQ_CLEAR_TIMEOUT, false) != nfc::STATUS_OK) {
    ESP_LOGVV(TAG, "IRQ still active after read; another message is pending");
  }
  return nfc::STATUS_OK;
}

uint8_t PN7160Spi::write_nfcc(nfc::NciMessage &tx) {
  const auto encoded = tx.encode();
  // The direction byte and the frame go out in one continuous transfer, as in rednblkx's PN7160 driver
  // (HomeKey-ESP32). ESPHome sends the direction byte, checks the answer and then sends the frame as a second
  // transfer; every few hours the NFCC then answered "ready" (0xFF) but lost the frame, and took the next
  // transfer's direction byte as data (CORE_INTERFACE_ERROR_NTF with connection ID 0x0A).
  std::array<uint8_t, 1 + nfc::NCI_PKT_MAX_SIZE> buf;
  buf[0] = TDD_SPI_WRITE;
  std::copy(encoded.begin(), encoded.end(), buf.begin() + 1);
  const size_t length = 1 + encoded.size();
  // the trace shows whether the NFCC had a message waiting for us when we started to write
  const bool irq_before = this->irq_pin_->digital_read();
  this->enable();
  this->transfer_array(buf.data(), length);
  this->disable();
  // The byte clocked in with the direction byte is 0xFF when the NFCC took the frame (UM11495, 6.3.3). If not,
  // it was waking from standby and ignored the frame; the caller sends the whole frame again.
  const uint8_t status = buf[0];
  const bool ready = status == 0xFF;
  this->trace_bus_(true, irq_before, status, encoded);
  if (!ready) {
    ESP_LOGV(TAG, "NFCC not ready for write (0x%02X)", status);
  }
  return ready ? nfc::STATUS_OK : nfc::STATUS_FAILED;
}

void PN7160Spi::dump_config() {
  PN7160::dump_config();
  LOG_PIN("  CS Pin: ", this->cs_);
}

}  // namespace esphome::pn7160_spi
