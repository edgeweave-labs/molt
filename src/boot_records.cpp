#include "boot_records.hpp"

#include <esp_log.h>

extern "C" {
#include <bootloader_common.h>
#include <esp_flash_partitions.h>
}

namespace molt::ota {
namespace {

constexpr char kTag[] = "ota";

struct Records {
  esp_ota_select_entry_t entry[2];
  int current;  // the one the bootloader goes by, or -1
};

bool read(Records& out) {
  const esp_partition_t* part = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (part == nullptr) return false;
  for (int i = 0; i < 2; ++i) {
    if (esp_partition_read(part, i * part->erase_size, &out.entry[i], sizeof(out.entry[i])) != ESP_OK) {
      return false;
    }
  }
  out.current = bootloader_common_get_active_otadata(out.entry);
  return true;
}

bool names(const esp_ota_select_entry_t& entry, const esp_partition_t* slot) {
  const int slots = esp_ota_get_app_partition_count();
  return slots > 0 && slot->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN &&
         slot->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX &&
         (entry.ota_seq - 1) % slots ==
             static_cast<uint32_t>(slot->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN);
}

bool holds_an_image(const esp_partition_t* slot) {
  esp_app_desc_t desc;
  return esp_ota_get_partition_description(slot, &desc) == ESP_OK;
}

}  // namespace

bool running_image_state(esp_ota_img_states_t& state) {
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running == nullptr) return false;
  Records records;
  if (read(records) && records.current >= 0 && names(records.entry[records.current], running)) {
    state = static_cast<esp_ota_img_states_t>(records.entry[records.current].ota_state);
    return true;
  }
  // The current record is that of another image: an update that waits for the
  // restart, or one the bootloader could not load.
  return esp_ota_get_state_partition(running, &state) == ESP_OK;
}

bool has_usable_record(const esp_partition_t* slot) {
  Records records;
  if (!read(records)) return false;
  for (const esp_ota_select_entry_t& entry : records.entry) {
    if (bootloader_common_ota_select_valid(&entry) && names(entry, slot)) return true;
  }
  return false;
}

bool has_lost_its_record(const esp_partition_t* slot) {
  Records records;
  if (!read(records)) return false;
  for (const esp_ota_select_entry_t& entry : records.entry) {
    if (entry.crc == bootloader_common_ota_select_crc(&entry) && names(entry, slot)) return false;
  }
  return true;
}

// Arming an update overwrites the record that is not current. That must never be
// the running image's, and an old record must not be left to vouch for the new
// image. Both are settled by making the running image's record the current one
// before anything is written.
esp_err_t secure_way_back() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* next = esp_ota_get_boot_partition();
  if (running == nullptr || next == nullptr || next == running) return ESP_OK;  // the usual case

  esp_err_t result = ESP_OK;
  if (running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
    // Factory has no record of its own, and boots when there is none.
    result = esp_ota_set_boot_partition(running);
  } else if (has_usable_record(running)) {
    // An update that waits for the restart, or that could not be loaded. Taking its
    // record back leaves it marked as rejected for a moment, hence the erase.
    ESP_LOGW(kTag, "this update takes the place of the one in slot %s", next->label);
    result = esp_ota_mark_app_invalid_rollback();
    if (result == ESP_OK) (void)esp_ota_invalidate_inactive_ota_data_slot();
  } else if (next->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY && holds_an_image(next)) {
    return ESP_OK;  // boot_factory() was called: factory is the way back
  } else {
    // The bootloader found its way here without a record, past an image it could
    // not load. This one runs and may stay: give it the record it lacks.
    ESP_LOGW(kTag, "the running image had no boot record; writing one");
    result = esp_ota_set_boot_partition(running);
    if (result == ESP_OK) result = esp_ota_mark_app_valid_cancel_rollback();
  }
  if (result != ESP_OK) {
    ESP_LOGE(kTag, "cannot make sure of the way back: %s", esp_err_to_name(result));
  }
  return result;
}

}  // namespace molt::ota
