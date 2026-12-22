#pragma once

#include <cstddef>
#include <cstdint>

#include "molt/ota_layout.hpp"

namespace ota {

// Why a pushed update is refused at begin(), before anything is erased.
enum class PushRefusal : uint8_t {
  None,
  // An update is already in progress, on this PushUpdate or from any other
  // feeder.
  Busy,
  // The partition table cannot sustain updates (fewer than two OTA slots).
  CannotReceive,
  // The announced size is zero or negative-by-wrap: nothing to receive.
  Empty,
  // The announced image cannot fit the smallest OTA slot, so it could not be
  // installed twice running. Refusing here costs a round trip; discovering it
  // after the slot was erased costs the spare copy.
  TooLarge,
};

// Pure, so every refusal is host-testable. Order matters only for which reason
// a caller sees first when several apply: the one that is cheapest to fix.
constexpr PushRefusal judge_push_begin(const SlotLayout& layout, bool active,
                                       std::size_t announced_bytes) {
  if (active) return PushRefusal::Busy;
  if (!layout.can_receive_update) return PushRefusal::CannotReceive;
  if (announced_bytes == 0) return PushRefusal::Empty;
  if (announced_bytes > layout.min_slot_bytes) return PushRefusal::TooLarge;
  return PushRefusal::None;
}

}  // namespace ota
