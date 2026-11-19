#pragma once

#include <cstddef>
#include <cstdint>

#include "molt/logring.h"

namespace remote_log {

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
// Install early in app_main, before anything worth reading is logged. The
// buffer is RAM only: a deep sleep or reboot empties it, and the new epoch
// tells a remote reader that sequence numbers started over.
bool install(std::size_t ring_bytes);

bool installed();

// molt_logring_read on the installed ring (see molt/logring.h for the exact
// meaning of every argument and result). Returns false when install() has not
// succeeded. Safe to call from any task while other tasks are logging.
bool read(bool has_after, uint32_t after, uint32_t epoch, uint32_t max_lines,
          char* text, std::size_t text_cap, molt_logline* out,
          uint32_t out_cap, molt_logread* res);

}  // namespace remote_log
