#pragma once

#include <cstddef>

namespace molt::ota {

// What the partition table on this device actually contains.
//
// Deliberately not configuration. partitions.csv already is each project's
// partition configuration, and a Kconfig option describing the same table
// would be a second source of truth free to disagree with the first. Molt
// reads the table instead, so configuring the layout means editing the table.
struct SlotLayout {
  // A device without one still updates. What it loses is the recovery path
  // that needs no code from Molt at all: with a blank or corrupt otadata the
  // ROM bootloader boots factory by itself.
  bool has_factory = false;
  int ota_slot_count = 0;
  // True when a rollback has an actual destination, rather than being assumed
  // to have one. esp_ota_mark_app_invalid_rollback_and_reboot fails when it
  // does not, and a guard that treats that failure as "rolled back" reboots
  // into the same unverified image indefinitely.
  bool rollback_possible = false;
  // False when the table cannot sustain updates: with zero OTA slots there is
  // nowhere for esp_ota_begin to write, and with exactly one, that slot is
  // the running partition as soon as anything has ever been installed into
  // it. esp_ota_get_next_update_partition(NULL) then falls back to returning
  // the running partition itself (its own default-OTA fallback, since there
  // is no "next" one), and esp_ota_begin refuses to open it with
  // ESP_ERR_OTA_PARTITION_CONFLICT (see app_update/esp_ota_ops.c). True only
  // with two or more OTA slots, where a different slot is always available
  // no matter which one is currently running.
  bool can_receive_update = false;
  // The smallest OTA slot, which is the real ceiling on image size: an image
  // that fits one slot but not the other still cannot be installed twice
  // running. The factory partition does not count, because no update is ever
  // written there. 0 without OTA slots.
  std::size_t min_slot_bytes = 0;
};

// The decision, split from the query so it can be tested. Everything above
// except `rollback_possible` is an observation; this is the one inference, and
// it is the one that is expensive to get wrong.
constexpr SlotLayout classify_slots(bool has_factory, int ota_slot_count,
                                    std::size_t min_slot_bytes) {
  SlotLayout layout;
  layout.has_factory = has_factory;
  layout.ota_slot_count = ota_slot_count;
  layout.min_slot_bytes = min_slot_bytes;
  // An update always lands in an OTA slot, so with none there is nothing to
  // undo. With one, the only other image is factory. With two, the inactive
  // slot serves whether or not a factory exists.
  layout.rollback_possible =
      ota_slot_count >= 2 || (ota_slot_count >= 1 && has_factory);
  layout.can_receive_update = ota_slot_count >= 2;
  return layout;
}

// Whether a length a server announced fits an address on the device. Narrowed to
// the device's 32-bit size_t, a longer one would look like some small, acceptable
// size. -1, "not announced", is fine.
constexpr bool length_fits_device(long long announced) {
  return announced <= 0xFFFFFFFFLL;
}

// Reads the running device's table. Cheap enough to call at startup and log.
SlotLayout slot_layout();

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
