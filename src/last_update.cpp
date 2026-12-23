#include "last_update.hpp"

#include <esp_app_desc.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <nvs.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <type_traits>

#include "boot_records.hpp"
#include "molt/ota.hpp"

namespace molt::ota {
namespace {

constexpr char kTag[] = "ota";
constexpr char kNamespace[] = "molt";
constexpr char kKey[] = "last_update";
constexpr std::uint8_t kFormat = 1;

// As stored.
struct Record {
  std::uint8_t format;
  std::uint8_t slot;           // esp_partition_subtype_t
  std::uint8_t armed;          // set until its trial has ended
  std::uint8_t given_up;       // the image judged itself unfit
  std::uint8_t failed_starts;  // trials that ended without a verdict
  std::uint8_t reserved[3];
  char version[32];
  std::uint8_t elf_sha256[32];
};
static_assert(sizeof(Record) == 72 && std::is_trivially_copyable<Record>::value,
              "stored, so it must not change without a new kFormat");

std::mutex g_mutex;  // the status is asked for on any task

// What could not be stored. Until the next reset it stands in for what is in NVS:
// a question would otherwise find the same thing to write every time, and NVS that
// is nearly full erases a sector at each attempt.
struct Unstored {
  bool any = false;
  bool nothing = false;  // the record was to be erased
  Record record;
} g_unstored;

bool load(Record& record) {
  if (g_unstored.any) {
    record = g_unstored.record;
    return !g_unstored.nothing;
  }
  nvs_handle_t handle;
  esp_err_t result = nvs_open(kNamespace, NVS_READONLY, &handle);
  if (result == ESP_OK) {
    std::size_t length = sizeof(record);
    result = nvs_get_blob(handle, kKey, &record, &length);
    nvs_close(handle);
    if (result == ESP_OK) return length == sizeof(record) && record.format == kFormat;
  }
  if (result != ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGW(kTag, "cannot read what became of the last update: %s", esp_err_to_name(result));
  }
  return false;
}

// Null: nothing to remember.
void store(const Record* record) {
  nvs_handle_t handle;
  esp_err_t result = nvs_open(kNamespace, NVS_READWRITE, &handle);
  if (result == ESP_OK) {
    result = record != nullptr ? nvs_set_blob(handle, kKey, record, sizeof(*record))
                               : nvs_erase_key(handle, kKey);
    if (result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
  }
  g_unstored.any = result != ESP_OK;
  if (result != ESP_OK) {
    g_unstored.nothing = record == nullptr;
    g_unstored.record = record != nullptr ? *record : Record{};
    ESP_LOGW(kTag, "cannot remember what became of the update: %s; a rejected one may be offered again",
             esp_err_to_name(result));
  }
}

void name_image(Record& record, const esp_app_desc_t& desc) {
  std::memcpy(record.version, desc.version, sizeof(record.version));
  std::memcpy(record.elf_sha256, desc.app_elf_sha256, sizeof(record.elf_sha256));
}

bool is_image(const Record& record, const esp_app_desc_t& desc) {
  return std::memcmp(record.version, desc.version, sizeof(record.version)) == 0 &&
         std::memcmp(record.elf_sha256, desc.app_elf_sha256, sizeof(record.elf_sha256)) == 0;
}

// The record for an image: the one there is, with its history, or a new one.
Record record_for(const esp_app_desc_t& desc, const esp_partition_t* slot) {
  Record record = {};
  if (!load(record) || !is_image(record, desc)) {
    record = {};
    record.format = kFormat;
    name_image(record, desc);
  }
  record.slot = static_cast<std::uint8_t>(slot->subtype);
  return record;
}

// True when the bootloader started the armed image and is back at another one.
bool trial_has_ended(const Record& record) {
  const auto subtype = static_cast<esp_partition_subtype_t>(record.slot);
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* slot = esp_partition_find_first(ESP_PARTITION_TYPE_APP, subtype, nullptr);
  if (slot == nullptr || running == nullptr || slot == running) return false;
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (esp_ota_get_state_partition(slot, &state) == ESP_OK) {
    // Pending, in a slot that is not running: started, but it could not be loaded.
    if (state != ESP_OTA_IMG_ABORTED && state != ESP_OTA_IMG_INVALID &&
        state != ESP_OTA_IMG_PENDING_VERIFY) {
      return false;
    }
  } else if (!has_lost_its_record(slot)) {
    return false;
  }
  // Another image there, or none that can be read: then this record may be out of
  // date, because the one about that image could not be written.
  esp_app_desc_t desc = {};
  return esp_ota_get_partition_description(slot, &desc) == ESP_OK && is_image(record, desc);
}

// Loads the record, after counting a trial that ended since it was written. This
// happens on the first question after the reset and before anything is written to
// the slot, so the boot record still is about this image.
bool load_settled(Record& record) {
  if (!load(record)) return false;
  if (record.armed == 0 || !trial_has_ended(record)) return true;
  record.armed = 0;
  if (record.failed_starts < UINT8_MAX) ++record.failed_starts;
  ESP_LOGW(kTag, "update %.32s was started and not confirmed (%u of %u)", record.version,
           static_cast<unsigned>(record.failed_starts), static_cast<unsigned>(kUpdateTrials));
  store(&record);
  return true;
}

}  // namespace

void record_armed(const esp_partition_t* slot) {
  const std::lock_guard<std::mutex> lock(g_mutex);
  esp_app_desc_t desc = {};
  if (esp_ota_get_partition_description(slot, &desc) != ESP_OK) return;
  Record record = record_for(desc, slot);
  record.armed = 1;
  store(&record);
}

void record_replaced() {
  const std::lock_guard<std::mutex> lock(g_mutex);
  Record record = {};
  if (!load_settled(record) || record.armed == 0) return;
  record.armed = 0;
  store(record.failed_starts > 0 || record.given_up != 0 ? &record : nullptr);
}

void record_given_up() {
  const std::lock_guard<std::mutex> lock(g_mutex);
  Record record = record_for(*esp_app_get_description(), esp_ota_get_running_partition());
  record.armed = 0;
  record.given_up = 1;
  store(&record);
}

void record_confirmed() {
  const std::lock_guard<std::mutex> lock(g_mutex);
  Record record = {};
  if (load(record)) store(nullptr);
}

LastUpdate last_update() {
  const std::lock_guard<std::mutex> lock(g_mutex);
  LastUpdate last;
  Record record = {};
  if (!load_settled(record) || record.armed != 0) return last;
  // It runs: it could not go back, or somebody installed it by cable.
  if (is_image(record, *esp_app_get_description())) return last;
  last.went_back = true;
  last.rejected = record.given_up != 0 || record.failed_starts >= kUpdateTrials;
  last.version.assign(record.version, strnlen(record.version, sizeof(record.version)));
  return last;
}

}  // namespace molt::ota
