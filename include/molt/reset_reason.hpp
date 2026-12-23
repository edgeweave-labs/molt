#pragma once

namespace molt::reset_reason {

// Why the chip started this run, as a short stable name (a string literal, so
// it can be kept and compared): the ESP-IDF esp_reset_reason() value, spelled
//   power_on  external  software  panic  int_wdt  task_wdt  other_wdt
//   deep_sleep  brownout  sdio  usb  jtag  efuse  pwr_glitch  cpu_lockup  unknown
// "power_on" means the chip lost power; "deep_sleep" is a wake from deep sleep
// (the wake source is a separate question: esp_sleep_get_wakeup_cause()).
// Read once at first use; the answer does not change during a run.
const char* name();

}  // namespace molt::reset_reason

// Temporary compatibility for the pre-rename short names. Everything Molt
// declares lives in molt::reset_reason now; the global `reset_reason` below
// only re-exports it, and every use prints a deprecation prompt naming the
// new qualifier. Define MOLT_NO_LEGACY_NAMESPACES (in the build, or before
// the first Molt include) to hide the short names entirely, which is required
// when the project has its own top-level `reset_reason`. The short names are
// removed in the release after next; new code uses molt::reset_reason.
#ifndef MOLT_NO_LEGACY_NAMESPACES
namespace [[deprecated(
    "Molt moved from the top-level `reset_reason` to `molt::reset_reason`; qualify the name")]] reset_reason {
using namespace molt::reset_reason;
}  // namespace reset_reason
#endif
