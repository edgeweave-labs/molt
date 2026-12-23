#pragma once

#include <cstdint>

namespace molt::ota {

// What the rollback guard should do about the image it is currently running.
enum class RollbackDecision : uint8_t {
  // Leave the slot alone. Either this is not a freshly written image, or its
  // state could not be read - both cases must be inert, because marking an
  // image valid is irreversible for that boot and rolling one back costs a
  // reboot.
  None,
  // The image proved itself; cancel the pending rollback so the next reset
  // stays on this slot.
  MarkValid,
  // The image did not prove itself. Go back deliberately rather than waiting for
  // a reset that may never come; for the two ways to do that see below.
  Rollback,
};

// The board this was extracted from could not lean on its watchdog to
// convert a hang into a rollback: CONFIG_ESP_TASK_WDT_PANIC was off there, so
// a stalled render task logged every five seconds forever and never reset. A
// bad image would have sat in PENDING_VERIFY indefinitely - never valid,
// never rolled back - which is why this reaches its own verdict from
// positive evidence rather than waiting for a reset that may never come. A
// consumer whose watchdog does panic still wants this: it means the
// rollback does not depend on a timeout being tuned correctly for a hang
// that has not happened yet.
//
// `state_readable` false covers a partition whose state could not be queried;
// `pending_verify` is true only for ESP_OTA_IMG_PENDING_VERIFY.
//
// Two pieces of evidence, both required:
//
// `renders` - some liveness signal from the running image advanced during
// the observation window. (The origin board used its LVGL render loop; any
// signal that only advances when the image is doing real work rather than
// spinning serves the same purpose.)
//
// `reachable` - the station holds an IP. Liveness alone was the whole test
// once, and it misses the failure that matters most for a device updated
// over the air: an image that runs perfectly and has broken its own
// networking marks itself valid and can never be reached again over that
// same network. Recovering from that needs some access path that does not
// depend on the network still working - a cable, a physical console,
// whatever the device has - and a consumer with no such path, relying on
// the network for everything, has the most to lose from skipping this
// check.
//
// This does not say a consumer needs Wi-Fi in general - a device can run
// standalone without it by design. It says an image that *arrived over the
// network* has to prove the network still works, and an image is only ever
// in PENDING_VERIFY because it arrived that way.
//
// The two failure directions are not symmetric, which is what settles the
// close call. Too strict costs a return to the previous working image, when for
// instance the access point happened to be down during the window. Too lenient
// costs a device that answers nothing until someone can get to it by whatever
// access path does not depend on the network.
//
// How to go back depends on which piece is missing, because rollback_and_reboot()
// is a verdict on the image: the update checks never offer that release again.
// - `renders` false is the image's own fault: call rollback_and_reboot().
// - Only `reachable` false may be the network's: restart with esp_restart(). An
//   unconfirmed image goes back all the same, and it counts as one of its
//   kUpdateTrials (ota.hpp). An image that broke its own networking uses them up;
//   a good one is installed again once the network is there.
constexpr RollbackDecision rollback_decision(bool state_readable,
                                             bool pending_verify, bool renders,
                                             bool reachable) {
  if (!state_readable || !pending_verify) return RollbackDecision::None;
  return renders && reachable ? RollbackDecision::MarkValid
                              : RollbackDecision::Rollback;
}

// What asking to boot the factory image should do.
enum class BootFactoryDecision : uint8_t {
  // There is no factory partition to go to. Refusing is the only honest answer:
  // pointing the bootloader at nothing would leave the device unbootable.
  NoFactory,
  // The running image already is the factory image and stays so over a reset.
  // Nothing to switch, and a reboot would only turn a no-op into an outage.
  AlreadyThere,
  // Point the bootloader at factory; the caller reboots.
  Switch,
};

// Recovery path for an update that boots but is not wanted (or a device that
// has to be brought back to the image that can receive a fresh one). The two
// facts are observations; the partition table is what is trusted, so a claim
// of "running from factory" on a table without one is still a refusal.
// `stays_in_factory`: running from factory, and the next reset boots it too.
constexpr BootFactoryDecision judge_boot_factory(bool has_factory,
                                                 bool stays_in_factory) {
  if (!has_factory) return BootFactoryDecision::NoFactory;
  return stays_in_factory ? BootFactoryDecision::AlreadyThere
                            : BootFactoryDecision::Switch;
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
namespace ota [[deprecated(
    "Molt moved from the top-level `ota` to `molt::ota`; qualify the name")]] {
using namespace molt::ota;
}  // namespace ota
#endif
