#include "molt/ota.hpp"

#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>

#include <atomic>

#include "boot_records.hpp"
#include "last_update.hpp"

namespace molt::ota {
namespace {

constexpr char kTag[] = "ota";

// Set from before ESP-IDF rewrites the running image's boot record, to confirm it
// or to reject it, until that has worked. It erases the record first: when the
// write then fails there is no record left to say "pending", and the next reset
// goes back all the same.
std::atomic<bool> g_rewrite_unfinished{false};

// The running image is unconfirmed and its boot record is gone (see above).
bool lost_boot_record() {
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  return g_rewrite_unfinished && !running_image_state(state);
}

}  // namespace

bool pending_verify(bool& readable) {
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (!running_image_state(state)) {
    if (g_rewrite_unfinished) {
      readable = true;
      return true;
    }
    // The factory partition has no otadata entry of its own, so this is the
    // normal answer on a factory boot rather than a fault. Either way the
    // guard must stay inert, which is what readable=false asks for.
    readable = false;
    return false;
  }
  readable = true;
  // New: its record was written again while it ran, so its next start is a trial.
  return state == ESP_OTA_IMG_PENDING_VERIFY || state == ESP_OTA_IMG_NEW ||
         (g_rewrite_unfinished && state != ESP_OTA_IMG_VALID);
}

esp_err_t mark_valid() {
  // ESP-IDF's call marks the *current boot record*, and that is not always the
  // running image's: once an update is armed it is the new image's, and marking
  // that valid would switch off the rollback of an image that never ran. So
  // it is only called when the running image is the one waiting for it.
  bool readable = false;
  if (!pending_verify(readable)) {
    if (!readable && esp_ota_get_running_partition()->subtype != ESP_PARTITION_SUBTYPE_APP_FACTORY &&
        esp_ota_get_boot_partition() == nullptr) {
      ESP_LOGE(kTag, "cannot tell whether the image is pending: boot records unreadable");
      return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
  }
  // A record lost to an earlier attempt is written anew first, as for an image
  // about to boot for the first time. ESP-IDF puts it in the place that is not
  // the previous image's, which stays the way back until the image is confirmed.
  esp_err_t result = lost_boot_record()
                         ? esp_ota_set_boot_partition(esp_ota_get_running_partition())
                         : ESP_OK;
  g_rewrite_unfinished = true;
  if (result == ESP_OK) result = esp_ota_mark_app_valid_cancel_rollback();
  if (result == ESP_OK) {
    g_rewrite_unfinished = false;
    record_confirmed();
    ESP_LOGI(kTag, "image marked valid; rollback cancelled");
  } else {
    ESP_LOGE(kTag, "marking image valid failed: %s", esp_err_to_name(result));
  }
  return result;
}

void rollback_and_reboot() {
  if (lost_boot_record()) {
    // Already undone: there is only the previous image's record left to boot by.
    ESP_LOGE(kTag, "image failed its verification window; going back");
    record_given_up();
    esp_restart();
  }
  // The same boot record as in mark_valid: with an update armed, ESP-IDF would
  // reject the new image, not the running one.
  if (esp_ota_get_boot_partition() != esp_ota_get_running_partition()) {
    ESP_LOGE(kTag, "not rolling back: the next boot is already set to another image");
    return;
  }
  if (!esp_ota_check_rollback_is_possible()) {
    // Rebooting anyway would just re-run the same unverified image, so stay put
    // and leave the board diagnosable over serial.
    ESP_LOGE(kTag, "image failed its verification window; there is nothing to roll back to");
    return;
  }
  ESP_LOGE(kTag, "image failed its verification window; rolling back");
  record_given_up();
  g_rewrite_unfinished = true;
  const esp_err_t result = esp_ota_mark_app_invalid_rollback();
  // Without the record saying so, a reset still leaves an image that is not
  // confirmed. One that is would only start again.
  bool readable = false;
  if (result == ESP_OK || pending_verify(readable)) esp_restart();
  g_rewrite_unfinished = false;
  ESP_LOGE(kTag, "rolling back failed: %s", esp_err_to_name(result));
}

esp_err_t boot_factory() {
  const esp_partition_t* factory = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
  const esp_partition_t* running = esp_ota_get_running_partition();
  // Running from factory is not enough: with an update armed, the next reset
  // leaves it.
  const bool stays_in_factory = running != nullptr &&
                                running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY &&
                                esp_ota_get_boot_partition() == running;
  switch (judge_boot_factory(factory != nullptr, stays_in_factory)) {
    case BootFactoryDecision::NoFactory:
      ESP_LOGE(kTag, "no factory partition to boot");
      return ESP_ERR_NOT_FOUND;
    case BootFactoryDecision::AlreadyThere:
      ESP_LOGW(kTag, "already running the factory image");
      return ESP_ERR_INVALID_STATE;
    case BootFactoryDecision::Switch:
      break;
  }
  record_replaced();
  const esp_err_t result = esp_ota_set_boot_partition(factory);
  if (result == ESP_OK) {
    g_rewrite_unfinished = false;  // no record of this image is wanted any more
    ESP_LOGW(kTag, "boot partition set to factory; reset to enter it");
  } else {
    ESP_LOGE(kTag, "setting the boot partition to factory failed: %s", esp_err_to_name(result));
  }
  return result;
}

std::string running_slot_name() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  return running != nullptr ? std::string(running->label) : std::string();
}

}  // namespace molt::ota
