#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include <esp_err.h>

#include "molt/ota.hpp"
#include "molt/ota_push_decision.hpp"
#include "molt/ota_session.hpp"

namespace molt::ota {

// The feeder for a device that is *pushed* an update by a remote sender (one
// that delivers the image in order, piece by piece) instead of pulling one itself.
// A pull feeder (ota_pull.hpp) owns its own HTTP loop; a push feeder is driven
// by whoever calls it, so this is a small object with begin / write / finish /
// abort around Session.
//
// What it adds to Session: the refusals that can be decided before any byte
// arrives (judge_push_begin: busy, no OTA slots, empty, bigger than the
// smallest slot), one update at a time, and ownership of the Session so an
// abandoned push cannot leave a half-open handle behind. Everything else --
// judging the image header, erasing, writing, validating, switching the boot
// partition -- is Session's. A consumer should not call esp_ota_* directly.
//
// An update that began and does not end armed publishes Phase::Failed once.
//
// Not thread-safe: one update at a time, owned by the task feeding it.
class PushUpdate {
 public:
  PushUpdate() = default;
  ~PushUpdate() { abort(); }
  PushUpdate(const PushUpdate&) = delete;
  PushUpdate& operator=(const PushUpdate&) = delete;

  // `size` is the total image size the sender announced. Refusals map to
  // ESP_ERR_INVALID_STATE (busy), ESP_ERR_NOT_SUPPORTED (cannot receive),
  // ESP_ERR_INVALID_ARG (empty), ESP_ERR_INVALID_SIZE (too large).
  esp_err_t begin(std::size_t size);

  // Bytes in order. Session judges the image header from the first bytes,
  // before erasing; a wrong file, chip or project fails here with
  // ESP_ERR_INVALID_VERSION and nothing has been erased. ESP_ERR_INVALID_STATE:
  // another feeder is writing. After an error, finish() or abort(): until then
  // the slot stays claimed and no other update can start.
  esp_err_t write(const uint8_t* data, std::size_t length);

  // Finalises, validates and points the bootloader at the new slot; the caller
  // reboots. The session is released whatever the result.
  esp_err_t finish();

  // Safe at any point, including when nothing is active.
  void abort();

  bool active() const { return session_ != nullptr; }

  // Where the device is running from and whether that image is still waiting
  // to be confirmed (ESP_OTA_IMG_PENDING_VERIFY).
  struct Status {
    std::string slot;   // "unknown" when it cannot be determined
    bool pending = false;
    // The running image's own version string (esp_app_desc_t::version, what the
    // build stamped into it). A consumer that reports its own release version
    // next to it can tell "the image I think I flashed" from "the image that
    // is actually running". Empty when it cannot be determined.
    std::string image;
    // What became of the last update, if it did not stay. `last_update.went_back`
    // answers "was it undone?"; that alone may have been a power cut.
    // `last_update.rejected` answers "is it pointless to send it again?".
    LastUpdate last_update;
  };
  static Status status();

  // Confirms the running image if (and only if) it is pending, cancelling the
  // bootloader's rollback. Call once the new image has proven itself -- for a
  // pushed update, after it first reached the sender and was accepted.
  // Harmless in the steady state. Same result as molt::ota::mark_valid(): unless it is
  // ESP_OK the next reset undoes the update, so report that, not success.
  [[nodiscard("unless this is ESP_OK the next reset undoes the update")]] static esp_err_t confirm();

  // Logs the slot layout, one line saying which slot is running (with its
  // image version and whether it is still pending confirmation), and what became of
  // the last update if it did not stay. Call once at boot so a table that cannot
  // update or roll back is visible before it matters, and so a log alone shows
  // whether an update took effect or was rolled back.
  static void report_boot();

 private:
  void report_failure(esp_err_t error);

  std::unique_ptr<Session> session_;
  bool failed_ = false;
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
namespace ota [[deprecated(
    "Molt moved from the top-level `ota` to `molt::ota`; qualify the name")]] {
using namespace molt::ota;
}  // namespace ota
#endif
