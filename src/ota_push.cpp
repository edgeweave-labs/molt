#include "molt/ota_push.hpp"

#include <esp_app_desc.h>
#include <esp_log.h>

#include <new>

#include "molt/ota.hpp"
#include "molt/ota_layout.hpp"

namespace ota {
namespace {

constexpr char kTag[] = "ota";

esp_err_t error_for(PushRefusal refusal) {
  switch (refusal) {
    case PushRefusal::None:
      return ESP_OK;
    case PushRefusal::Busy:
      return ESP_ERR_INVALID_STATE;
    case PushRefusal::CannotReceive:
      return ESP_ERR_NOT_SUPPORTED;
    case PushRefusal::Empty:
      return ESP_ERR_INVALID_ARG;
    case PushRefusal::TooLarge:
      return ESP_ERR_INVALID_SIZE;
  }
  return ESP_FAIL;
}

// update_was_rejected() walks every slot and logs a warning per rejected one, so
// it is read once and remembered: the answer cannot change while the device
// runs (only a boot decides it, and writing the slot again clears it, which
// finish() reports through the reboot that follows).
bool rejected_at_boot() {
  static int cached = -1;
  if (cached < 0) cached = update_was_rejected() ? 1 : 0;
  return cached == 1;
}

std::string running_image_version() {
  const esp_app_desc_t* desc = esp_app_get_description();
  return desc != nullptr ? std::string(desc->version) : std::string();
}

}  // namespace

esp_err_t PushUpdate::begin(std::size_t size) {
  const PushRefusal refusal = judge_push_begin(slot_layout(), active() || !Session::available(), size);
  if (refusal != PushRefusal::None) {
    ESP_LOGW(kTag, "push refused (%u bytes): reason %d",
             static_cast<unsigned>(size), static_cast<int>(refusal));
    return error_for(refusal);
  }
  failed_ = false;
  session_.reset(new (std::nothrow) Session(size));
  return session_ != nullptr ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t PushUpdate::write(const uint8_t* data, std::size_t length) {
  if (session_ == nullptr) return ESP_ERR_INVALID_STATE;
  const esp_err_t result = session_->write(data, length);
  if (result != ESP_OK) report_failure(result);
  return result;
}

// Once per update: a caller that aborts after a failed write has nothing new to
// say.
void PushUpdate::report_failure(esp_err_t error) {
  if (failed_) return;
  failed_ = true;
  // Another feeder got there first: the progress on show is that one's.
  if (error == ESP_ERR_INVALID_STATE) return;
  Progress progress;
  progress.phase = Phase::Failed;
  progress.message = error == ESP_OK ? "Update was abandoned"
                                     : update_error_message(error, session_->verdict());
  publish_progress(progress);
}

esp_err_t PushUpdate::finish() {
  if (session_ == nullptr) return ESP_ERR_INVALID_STATE;
  const esp_err_t result = session_->finish();
  if (result != ESP_OK) report_failure(result);
  session_.reset();
  return result;
}

void PushUpdate::abort() {
  if (session_ == nullptr) return;
  session_->abort();
  report_failure(ESP_OK);
  session_.reset();
}

PushUpdate::Status PushUpdate::status() {
  Status s;
  s.slot = running_slot_name();
  if (s.slot.empty()) s.slot = "unknown";
  bool readable = false;
  s.pending = pending_verify(readable);
  s.image = running_image_version();
  s.rejected = rejected_at_boot();
  return s;
}

esp_err_t PushUpdate::confirm() { return mark_valid(); }

void PushUpdate::report_boot() {
  (void)slot_layout();  // logs the layout line
  const Status s = status();
  ESP_LOGI(kTag, "running slot=%s image=%s pending_verify=%d previous_update_rejected=%d",
           s.slot.c_str(), s.image.empty() ? "unknown" : s.image.c_str(),
           s.pending ? 1 : 0, s.rejected ? 1 : 0);
  if (s.rejected) {
    ESP_LOGW(kTag, "a previous update was rejected by the bootloader");
  }
}

}  // namespace ota
