#pragma once

#include <cstddef>

namespace ota {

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
  // The smallest app slot, which is the real ceiling on image size: an image
  // that fits one slot but not the other still cannot be installed twice
  // running.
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
  return layout;
}

// Reads the running device's table. Cheap enough to call at startup and log.
SlotLayout slot_layout();

}  // namespace ota
