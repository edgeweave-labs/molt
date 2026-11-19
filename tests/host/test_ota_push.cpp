#include "molt/ota_push_decision.hpp"

#include "test_support.hpp"

namespace {
// The partition table both edgeweave boards use: factory + two 2 MB OTA slots.
const ota::SlotLayout kTwoSlots = ota::classify_slots(true, 2, 0x200000);
}  // namespace

HOST_TEST(push_begin_accepts_an_image_that_fits_the_smallest_slot) {
  EXPECT_TRUE(ota::judge_push_begin(kTwoSlots, false, 1024 * 1024) ==
              ota::PushRefusal::None);
  // Exactly the slot size still fits; one byte over does not.
  EXPECT_TRUE(ota::judge_push_begin(kTwoSlots, false, 0x200000) ==
              ota::PushRefusal::None);
  EXPECT_TRUE(ota::judge_push_begin(kTwoSlots, false, 0x200001) ==
              ota::PushRefusal::TooLarge);
}

// Refusing at begin costs one round trip; finding out after the spare slot was
// erased costs the spare copy.
HOST_TEST(push_begin_refuses_a_table_that_cannot_sustain_updates) {
  const ota::SlotLayout one_slot = ota::classify_slots(true, 1, 0x200000);
  EXPECT_TRUE(ota::judge_push_begin(one_slot, false, 4096) ==
              ota::PushRefusal::CannotReceive);
  const ota::SlotLayout none = ota::classify_slots(true, 0, 0);
  EXPECT_TRUE(ota::judge_push_begin(none, false, 4096) ==
              ota::PushRefusal::CannotReceive);
}

HOST_TEST(push_begin_refuses_an_empty_announcement) {
  EXPECT_TRUE(ota::judge_push_begin(kTwoSlots, false, 0) ==
              ota::PushRefusal::Empty);
}

HOST_TEST(push_begin_refuses_a_second_update_while_one_is_active) {
  EXPECT_TRUE(ota::judge_push_begin(kTwoSlots, true, 4096) ==
              ota::PushRefusal::Busy);
  // Busy wins over everything else: the caller must finish or abort first.
  EXPECT_TRUE(ota::judge_push_begin(kTwoSlots, true, 0) ==
              ota::PushRefusal::Busy);
}

HOST_TEST(push_decision_is_a_constant_expression) {
  static_assert(ota::judge_push_begin(ota::classify_slots(true, 2, 0x200000),
                                      false, 1) == ota::PushRefusal::None,
                "a small image fits");
  EXPECT_TRUE(true);
}
