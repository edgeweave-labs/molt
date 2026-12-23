#pragma once

#include <cstddef>
#include <cstdint>

#include <esp_err.h>
#include <esp_ota_ops.h>

#include "molt/ota_image.hpp"
#include "molt/ota_prefix.hpp"
#include "molt/ota_progress.hpp"

namespace molt::ota {

// A short ASCII reason for an error Session (or a feeder built on it) returned.
// `verdict` is Session::verdict(), for the case that the image itself was refused.
const char* update_error_message(esp_err_t error, ImageVerdict verdict);

// The single write path every feeder shares: whatever the feeder is -- a URL
// pull streaming an HTTP response, or another transport a consumer builds on
// this -- it only supplies bytes. Neither partitions nor validation are its
// concern.
//
// Not thread-safe and not meant to be: a Session is owned by the task feeding
// it. There is one update at a time on the device, though, and that is enforced
// here for every feeder: while one Session is writing, opening the slot answers
// ESP_ERR_INVALID_STATE. An update written after another was armed, but before
// the restart, takes its place.
class Session {
 public:
  // total_bytes 0 means the feeder never learned the size (no
  // Content-Length). Progress::percent then stays at its -1 default rather
  // than inventing a figure; how a consumer renders "unknown" is up to it —
  // the origin board that motivated this rendered a plain "working" state on
  // its display.
  //
  // expected_chip_id is forwarded to the PrefixInspector that judges every
  // upload; it defaults to the part this firmware was built for, which
  // consumers are ESP32-S3 boards. A device built for another chip passes its
  // own ESP_CHIP_ID_* here -- see ota_image.hpp's own comment on why this is
  // a parameter rather than a fixed default with no way out.
  explicit Session(std::size_t total_bytes,
                   uint16_t expected_chip_id = kChipIdThisBuild);
  ~Session();

  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  // Feeds one chunk. The slot is not erased and esp_ota_begin is not called
  // until enough bytes have arrived to judge the image, so a wrong file costs
  // nothing. Returns ESP_ERR_INVALID_VERSION when the image is rejected -
  // check verdict() for which rejection - and ESP_ERR_INVALID_SIZE when it is
  // larger than the slot. update_error_message() has a text for each.
  esp_err_t write(const uint8_t* data, std::size_t length);

  // Finalises and points the bootloader at the new slot. The caller reboots.
  // Fails if the image was never judged, i.e. the upload ended inside the
  // header.
  esp_err_t finish();

  // Safe at any point, including before the slot was ever opened. Called by
  // the destructor, so an abandoned upload cannot leave a half-open handle.
  void abort();

  // Whether no Session is writing.
  static bool available();

  ImageVerdict verdict() const { return prefix_.verdict(); }
  const ImageInfo& image() const { return prefix_.info(); }
  std::size_t written() const { return written_; }

 private:
  esp_err_t open_slot();
  esp_err_t open_claimed_slot();
  esp_err_t write_to_flash(const uint8_t* data, std::size_t length);
  void publish(Phase phase);

  PrefixInspector prefix_;
  esp_ota_handle_t handle_ = 0;
  const esp_partition_t* partition_ = nullptr;
  std::size_t total_ = 0;
  std::size_t written_ = 0;
  // Last percentage actually published. Republishing an unchanged figure
  // costs a handler call for no new information, and on the origin board's
  // reflective display a full repaint was visible even when the number had
  // not moved — a cost general enough to avoid here regardless of what a
  // consumer's handler does with it.
  int published_percent_ = -1;
  bool open_ = false;
  bool finished_ = false;
};

}  // namespace molt::ota

// Temporary compatibility for the pre-rename short names. Everything Molt
// declares lives in molt::ota now; the global `ota` below only re-exports it,
// and every use prints a deprecation prompt naming the new qualifier. Define
// MOLT_NO_LEGACY_NAMESPACES (in the build, or before the first Molt include)
// to hide the short names entirely, which is required when the project has
// its own top-level `ota`. The short names are removed in the release after
// next; new code uses molt::ota from the start.
#ifndef MOLT_NO_LEGACY_NAMESPACES
namespace [[deprecated(
    "Molt moved from the top-level `ota` to `molt::ota`; qualify the name")]] ota {
using namespace molt::ota;
}  // namespace ota
#endif
