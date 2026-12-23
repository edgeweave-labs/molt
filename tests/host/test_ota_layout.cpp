#include "molt/ota_layout.hpp"

#include "test_support.hpp"

// A device with one OTA slot and no factory has nowhere to roll back to. Saying
// otherwise would have the guard mark an image invalid and reboot into the same
// image, forever.
HOST_TEST(ota_layout_reports_rollback_only_when_there_is_somewhere_to_go) {
  // Two OTA slots: the inactive one is the target.
  EXPECT_TRUE(molt::ota::classify_slots(false, 2, 0x200000).rollback_possible);
  // One OTA slot plus factory: factory is the target.
  EXPECT_TRUE(molt::ota::classify_slots(true, 1, 0x200000).rollback_possible);
  // Both: still fine.
  EXPECT_TRUE(molt::ota::classify_slots(true, 2, 0x200000).rollback_possible);
  // One OTA slot, no factory: nowhere to go.
  EXPECT_TRUE(!molt::ota::classify_slots(false, 1, 0x200000).rollback_possible);
  // A table with no OTA slot at all cannot receive an update, let alone undo
  // one.
  EXPECT_TRUE(!molt::ota::classify_slots(true, 0, 0x200000).rollback_possible);
  EXPECT_TRUE(!molt::ota::classify_slots(false, 0, 0).rollback_possible);
}

// A single OTA slot can accept exactly one update (factory -> ota_0) and
// then never another: esp_ota_get_next_update_partition falls back to the
// running partition once nothing else is left to offer, and esp_ota_begin
// then refuses it as a conflict. Only two or more OTA slots keep working no
// matter which one is currently running.
HOST_TEST(ota_layout_reports_whether_updates_can_land_at_all) {
  EXPECT_TRUE(!molt::ota::classify_slots(true, 0, 0).can_receive_update);
  EXPECT_TRUE(!molt::ota::classify_slots(false, 0, 0).can_receive_update);
  EXPECT_TRUE(!molt::ota::classify_slots(true, 1, 0x200000).can_receive_update);
  EXPECT_TRUE(!molt::ota::classify_slots(false, 1, 0x200000).can_receive_update);
  EXPECT_TRUE(molt::ota::classify_slots(true, 2, 0x200000).can_receive_update);
  EXPECT_TRUE(molt::ota::classify_slots(false, 2, 0x200000).can_receive_update);
}

HOST_TEST(ota_layout_passes_the_observed_facts_through_unchanged) {
  const molt::ota::SlotLayout layout = molt::ota::classify_slots(true, 2, 0x200000);
  EXPECT_TRUE(layout.has_factory);
  EXPECT_EQ(layout.ota_slot_count, 2);
  EXPECT_EQ(layout.min_slot_bytes, static_cast<std::size_t>(0x200000));
}

// constexpr is not decoration here: a device that wants to reject an oversized
// image at compile time against a known table should be able to.
HOST_TEST(ota_layout_refuses_a_length_that_wraps_on_the_device) {
  EXPECT_TRUE(molt::ota::length_fits_device(-1));
  EXPECT_TRUE(molt::ota::length_fits_device(0xFFFFFFFFLL));
  EXPECT_TRUE(!molt::ota::length_fits_device(0x100000000LL));
  EXPECT_TRUE(!molt::ota::length_fits_device(0x100000000LL + 4096));
}

HOST_TEST(ota_layout_classification_is_a_constant_expression) {
  constexpr molt::ota::SlotLayout layout = molt::ota::classify_slots(true, 2, 0x200000);
  static_assert(layout.rollback_possible, "factory plus two slots can roll back");
  static_assert(layout.min_slot_bytes == 0x200000, "size passes through");
  EXPECT_TRUE(layout.rollback_possible);
}
