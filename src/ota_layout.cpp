#include "molt/ota_layout.hpp"

#include <esp_log.h>
#include <esp_partition.h>

#include <algorithm>
#include <limits>

namespace molt::ota {
namespace {

constexpr char kTag[] = "ota";

}  // namespace

SlotLayout slot_layout() {
  bool has_factory = false;
  int ota_slots = 0;
  std::size_t smallest = std::numeric_limits<std::size_t>::max();

  esp_partition_iterator_t it = esp_partition_find(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  for (; it != nullptr; it = esp_partition_next(it)) {
    const esp_partition_t* part = esp_partition_get(it);
    if (part == nullptr) continue;
    if (part->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
      // Not counted in the smallest slot: nothing here ever writes factory, so
      // a small rescue image there does not limit the size of an update.
      has_factory = true;
    } else if (part->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_0 &&
               part->subtype <= ESP_PARTITION_SUBTYPE_APP_OTA_15) {
      ++ota_slots;
      smallest = std::min(smallest, static_cast<std::size_t>(part->size));
    }
    // Anything else is a test or bootloader app partition: not somewhere an
    // update can land.
  }
  // Deliberate no-op, not a stray leftover: esp_partition_next already released
  // `it` and returned NULL once the list ran out (see esp_partition/partition.c),
  // and esp_partition_iterator_release documents NULL as a safe argument. IDF's
  // own esp_partition_verify keeps the same trailing release after its loop.
  esp_partition_iterator_release(it);

  const SlotLayout layout = classify_slots(
      has_factory, ota_slots,
      smallest == std::numeric_limits<std::size_t>::max() ? 0 : smallest);

  // Logged once rather than left to be inferred from a later failure. A device
  // that cannot roll back is a fact worth seeing before an update, not after.
  ESP_LOGI(kTag,
           "layout: factory=%s ota_slots=%d rollback=%s updates=%s "
           "smallest_slot=%u bytes",
           layout.has_factory ? "yes" : "no", layout.ota_slot_count,
           layout.rollback_possible ? "possible" : "UNAVAILABLE",
           layout.can_receive_update ? "possible" : "UNAVAILABLE",
           static_cast<unsigned>(layout.min_slot_bytes));
  return layout;
}

}  // namespace molt::ota
