#pragma once

#include <cstdint>
#include <string>

namespace ota {

enum class PullResult : uint8_t {
  // Written and the bootloader is pointed at it. The caller reboots; the
  // rollback guard decides whether it stays.
  Armed,
  InsecureUrl,
  // The URL is https, the server redirects to an address that is not.
  InsecureRedirect,
  TransportFailed,
  ImageRejected,
  WriteFailed,
  // esp_ota_begin refused a new slot because the running image is still
  // ESP_OTA_IMG_PENDING_VERIFY (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE). No
  // slot can be written until that image is marked valid (ota::mark_valid)
  // or rolled back -- this is not a flash fault, so it is distinguished from
  // WriteFailed rather than folded into it.
  RollbackPending,
  // Another feeder is writing an update. Nothing was written, and no Phase::Failed
  // is published: the progress on show is the other one's. Try again later.
  Busy,
};

// Downloads firmware over HTTPS and feeds it through the same ota::Session the
// browser upload uses, so both feeders get the same header validation, the
// same erase-only-once-judged ordering, and the same progress reporting. This
// is why it is built on esp_http_client rather than esp_https_ota: the latter
// runs its own private begin/write/end and leaves no way to interpose a
// consumer's own checks.
//
// Blocking, and it holds a 4 KiB buffer plus a TLS session - call it from a
// task with room for both, never from a caller that cannot afford to block
// (the origin board's rule was: never from its LVGL thread).
//
// Does not reboot. The caller decides when, so a device mid-update is not
// restarted out from under whoever triggered it.
PullResult pull_from_url(const std::string& url);

// ASCII, safe to log or render.
const char* pull_result_message(PullResult result);

// Runs pull_from_url on its own task and restarts the device if it arms a
// slot.
//
// A caller that cannot afford to block needs exactly this and cannot do it
// inline: an HTTP handler that ran the download itself would stall the
// server for the length of it, and a client that gave up and retried during
// that stall would start a second update on top of the first. Any other
// caller with the same constraint gets the same protection by going through
// this one entry point instead of writing its own task - on the origin board
// (ESP32-S3-RLCD-4.2) the second such caller was a settings row on the LVGL
// thread, where running inline would have frozen the display and tripped the
// watchdog; routing both callers through start_pull also kept them from
// drifting into two different notions of what "installing" meant.
//
// Returns false if the task could not be created, if another feeder is writing
// an update, or if a pull is already
// running - two concurrent pulls would mean two ota::Session instances
// calling esp_ota_write() against the same partition at once, so a second
// call while one is in flight is refused rather than started alongside it.
// The outcome of a started download arrives through ota::Session's progress
// handler, not through this return value.
bool start_pull(const std::string& url);

}  // namespace ota
