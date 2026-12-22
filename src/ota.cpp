#include "molt/ota.hpp"

#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>

#include <atomic>
#include <cstring>

namespace ota {
namespace {

constexpr char kTag[] = "ota";

// Set from before ESP-IDF rewrites the running image's boot record until that
// has worked. It erases the record first: when the write then fails there is no
// record left to say "pending", and the next reset goes back all the same.
std::atomic<bool> g_confirm_unfinished{false};

// A confirmation was begun and `state` does not say it was finished.
bool still_unconfirmed(esp_ota_img_states_t state) {
  return g_confirm_unfinished && state != ESP_OTA_IMG_VALID;
}

// The running image is unconfirmed and its boot record is gone (see above).
bool lost_boot_record() {
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  return g_confirm_unfinished &&
         esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK;
}

}  // namespace

bool pending_verify(bool& readable) {
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running == nullptr) {
    readable = false;
    return false;
  }
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (esp_ota_get_state_partition(running, &state) != ESP_OK) {
    if (lost_boot_record()) {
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
  return state == ESP_OTA_IMG_PENDING_VERIFY || still_unconfirmed(state);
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
  g_confirm_unfinished = true;
  if (result == ESP_OK) result = esp_ota_mark_app_valid_cancel_rollback();
  if (result == ESP_OK) {
    g_confirm_unfinished = false;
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
    esp_restart();
  }
  // The same boot record as in mark_valid: with an update armed, ESP-IDF would
  // reject the new image, not the running one.
  if (esp_ota_get_boot_partition() != esp_ota_get_running_partition()) {
    ESP_LOGE(kTag, "not rolling back: the next boot is already set to another image");
    return;
  }
  ESP_LOGE(kTag, "image failed its verification window; rolling back");
  const esp_err_t result = esp_ota_mark_app_invalid_rollback_and_reboot();
  // Only reached when there is nothing to roll back to. Rebooting anyway
  // would just re-run the same unverified image, so stay put and leave the
  // board diagnosable over serial.
  ESP_LOGE(kTag, "rollback unavailable: %s", esp_err_to_name(result));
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
  const esp_err_t result = esp_ota_set_boot_partition(factory);
  if (result == ESP_OK) {
    g_confirm_unfinished = false;  // no record of this image is wanted any more
    ESP_LOGW(kTag, "boot partition set to factory; reset to enter it");
  } else {
    ESP_LOGE(kTag, "setting the boot partition to factory failed: %s", esp_err_to_name(result));
  }
  return result;
}

namespace {

// The first slot whose image was tried and given up on, or null.
const esp_partition_t* rejected_slot() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_partition_iterator_t it = esp_partition_find(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  const esp_partition_t* rejected = nullptr;
  while (it != nullptr) {
    const esp_partition_t* part = esp_partition_get(it);
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    // Skip the slot we booted from: it is either valid or still pending, and
    // the rollback guard owns that verdict. Pending in any *other* slot means
    // the bootloader started that image, could not load it and came back here.
    if (part != running &&
        esp_ota_get_state_partition(part, &state) == ESP_OK &&
        (state == ESP_OTA_IMG_INVALID || state == ESP_OTA_IMG_ABORTED ||
         state == ESP_OTA_IMG_PENDING_VERIFY)) {
      ESP_LOGW(kTag, "slot %s is recorded as a rejected image", part->label);
      if (rejected == nullptr) rejected = part;
    }
    it = esp_partition_next(it);
  }
  // Deliberate no-op, not a stray leftover: esp_partition_next already
  // released `it` and returned NULL once the list ran out (see
  // esp_partition/partition.c), and esp_partition_iterator_release documents
  // NULL as a safe argument. IDF's own esp_partition_verify keeps the same
  // trailing release after its loop for the same reason -- see also
  // ota_layout.cpp's slot_layout(), which has the identical pattern.
  esp_partition_iterator_release(it);
  return rejected;
}

}  // namespace

bool update_was_rejected() { return rejected_slot() != nullptr; }

std::string rejected_version() {
  const esp_partition_t* slot = rejected_slot();
  esp_app_desc_t desc = {};
  if (slot == nullptr || esp_ota_get_partition_description(slot, &desc) != ESP_OK) return {};
  return std::string(desc.version, strnlen(desc.version, sizeof(desc.version)));
}

std::string running_slot_name() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  return running != nullptr ? std::string(running->label) : std::string();
}

}  // namespace ota
