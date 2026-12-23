#pragma once

#include <cstddef>
#include <cstdint>

#include "molt/ota_layout.hpp"

namespace molt::ota {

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

}  // namespace molt::ota

// Temporary compatibility for the pre-rename short names. Everything Molt
// declares lives in molt::ota now; the global `ota` below only re-exports it,
// and every use prints a deprecation prompt naming the new qualifier. Define
// MOLT_NO_LEGACY_NAMESPACES (in the build, or before the first Molt include)
// to hide the short names entirely, which is required when the project has
// its own top-level `ota`. The short names are removed in the release after
// next; new code uses molt::ota from the start.
#ifndef MOLT_NO_LEGACY_NAMESPACES
namespace [[deprecated(
    "Molt moved from the top-level `ota` to `molt::ota`; qualify the name")]] ota {
using namespace molt::ota;
}  // namespace ota
#endif
