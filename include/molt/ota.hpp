#pragma once

#include <cstdint>
#include <string>

#include <esp_err.h>

#include "molt/ota_decision.hpp"

namespace molt::ota {

// True when the running image has been written but not yet confirmed, i.e.
// ESP_OTA_IMG_PENDING_VERIFY. False for the factory image and for any slot
// already marked valid, which is the normal steady state and must stay inert.
//
// `readable` is set false when the partition state could not be queried at
// all; callers must treat that as "do nothing" rather than as "not pending",
// which is why it is reported separately instead of folded into the result.
bool pending_verify(bool& readable);

// Cancels the pending rollback for the running image. ESP_OK when the image is
// marked, and also when it was not pending and there was nothing to do (so
// calling it on every healthy boot, or after an update was armed, is harmless).
// Anything else means the rollback still stands: the next reset goes back to
// the previous image, so do not report the update as kept. It may be called
// again; until it answers ESP_OK the image counts as pending.
[[nodiscard("unless this is ESP_OK the next reset undoes the update")]] esp_err_t mark_valid();

// Marks the running image bad and reboots into the previous one. Does not
// return on success. Returns without doing anything when there is no image to go
// back to, or when the next boot is already set to another image. This is a
// verdict: the update checks do not offer this version again (last_update).
//
// Called explicitly rather than left to a watchdog reset: whether a hang resets
// a device at all depends on watchdog-panic configuration, which is a
// per-project Kconfig choice Molt does not control (the origin board runs its
// task watchdog without panic, so a hang there never resets on its own).
void rollback_and_reboot();

// Points the bootloader at the factory partition so the next reset boots it.
// Does not reboot: the caller decides when (a remote caller wants its reply
// delivered first). The decision is the pure judge_boot_factory.
//
// Returns ESP_OK when the boot partition was switched, ESP_ERR_NOT_FOUND when
// the table has no factory partition, and ESP_ERR_INVALID_STATE when the
// running image already is the factory image and the next reset boots it again
// (nothing to switch to; callers that only want to *be* in factory can treat
// that as success). Called from factory after an update was armed, it takes the
// update back. Any other
// value is what esp_ota_set_boot_partition returned.
//
// Factory is only ever booted here, never written: Molt does not write it.
// Under CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE the factory image runs without a
// pending-verify state of its own, so no confirmation is needed for it to stay.
esp_err_t boot_factory();

// How often an update is started before the update checks stop offering it, when no
// trial ended in a verdict.
//
// The bootloader starts an update once per installation: any reset before
// mark_valid() goes back to the previous image. That one reset may have been a
// crash, or somebody pulling the plug, and nothing tells them apart. So it does
// not condemn the image; the third time in a row does.
inline constexpr unsigned kUpdateTrials = 3;

// What became of the last update that was armed, when it did not stay.
struct LastUpdate {
  // It was started and not confirmed, or could not be loaded, or the power went
  // while it was being started, and the device is back at the image before it.
  bool went_back = false;
  // It is not to be installed again: it gave up on itself (rollback_and_reboot) or
  // went back kUpdateTrials times. The update checks (ota_source.hpp) do not offer
  // it: it is still the newest one on the server, and would end the same way, for
  // ever. Implies went_back.
  bool rejected = false;
  std::string version;  // of that image, from its own header; empty without went_back
};

// Reads the record Molt keeps in NVS (namespace "molt"), which names the image by
// its version and build, not by its slot: a later download that breaks off
// changes nothing here. The record goes when an update is confirmed and changes when
// another one is armed: only the last one is remembered. Nothing is reported while the
// device runs that very image, wherever it came from. nvs_flash_init() must have been
// called; without it, or when the record cannot be read or written, nothing counts
// as rejected.
//
// Call it on a task whose stack is in internal RAM: it reads flash, and writes
// once after a trial has ended.
LastUpdate last_update();

// Human-readable running-slot name ("factory", "ota_0", ...) for logs and for
// whatever status surface a consumer has -- a display, a serial console, or
// both. Empty when it cannot be determined.
std::string running_slot_name();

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
