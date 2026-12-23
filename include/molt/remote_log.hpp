#pragma once

#include <cstddef>
#include <cstdint>

#include "molt/logring.h"

namespace molt::remote_log {

// Makes everything ESP_LOG prints also land in a RAM ring buffer, so a device
// can hand its recent log to a remote reader without a serial cable. Serial
// output is unchanged: the previously installed vprintf (or the default one)
// is still called with the same arguments, after the copy.
//
// The ring is allocated once from internal RAM (not PSRAM: the hook can run
// while flash operations have the cache off, and PSRAM is unreachable then)
// and lives for the life of the firmware. `ring_bytes` must hold several of
// the longest line (see molt/logring.h). Idempotent: a second call is a no-op
// that reports whether the first one worked.
//
// Install early in app_main, before anything worth reading is logged. This
// variant's buffer is ordinary RAM: a deep sleep or reboot empties it, and the
// new epoch tells a remote reader the device restarted. To keep the log across
// those, use install_persistent() instead (one or the other, not both).
bool install(std::size_t ring_bytes);

// Same hook, but the ring lives in memory the caller provides and that a
// restart does not clear (on ESP-IDF: RTC_NOINIT_ATTR; see PersistentStore).
// The previous run's lines are still readable after a reboot, a panic, a
// watchdog reset or a deep sleep; after a power loss the memory is garbage, the
// header's checksum rejects it and the log starts empty (see molt/logring.h).
// A separator line goes in first:
//   === boot #N reset=<molt::reset_reason::name()> kept=<lines of the previous run> ===
// (kept=0 and boot #1 right after the memory was found invalid.) Because the
// ring is in the slow RTC memory the log is smaller than a RAM ring would be
// and each line costs a little more; pick the size with that in mind.
// Idempotent like install().
template <std::size_t N>
struct PersistentStore {
  molt_logring_persist state;
  std::uint8_t bytes[N];
};

bool install_persistent(molt_logring_persist* state, std::uint8_t* bytes,
                        std::size_t byte_count);

template <std::size_t N>
bool install_persistent(PersistentStore<N>& store) {
  return install_persistent(&store.state, store.bytes, N);
}

// Which run of the persistent ring this is: 1 right after the memory was found
// invalid (first boot, power loss), then one more per boot. 0 when the ring is
// not persistent or not installed.
std::uint32_t boot_count();

bool installed();

// molt_logring_read on the installed ring (see molt/logring.h for the exact
// meaning of every argument and result). Returns false when install() has not
// succeeded. Safe to call from any task while other tasks are logging.
bool read(bool has_after, uint32_t after, uint32_t epoch, uint32_t max_lines,
          char* text, std::size_t text_cap, molt_logline* out,
          uint32_t out_cap, molt_logread* res);

}  // namespace molt::remote_log

// Temporary compatibility for the pre-rename short names. Everything Molt
// declares lives in molt::remote_log now; the global `remote_log` below only
// re-exports it, and every use prints a deprecation prompt naming the new
// qualifier. Define MOLT_NO_LEGACY_NAMESPACES (in the build, or before the
// first Molt include) to hide the short names entirely, which is required
// when the project has its own top-level `remote_log`. The short names are
// removed in the release after next; new code uses molt::remote_log.
#ifndef MOLT_NO_LEGACY_NAMESPACES
namespace remote_log [[deprecated(
    "Molt moved from the top-level `remote_log` to `molt::remote_log`; qualify the name")]] {
using namespace molt::remote_log;
}  // namespace remote_log
#endif
