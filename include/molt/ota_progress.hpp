#pragma once

#include <cstdint>

namespace molt::ota {

enum class Phase : uint8_t {
  Idle,
  // An image is on offer and something is waiting for a person to accept it.
  // Nothing has been erased and nothing has been written.
  Confirming,
  // Bytes arriving from a feeder and going into the inactive slot. `percent` is
  // meaningful only here.
  Receiving,
  // Received and being finalised: the image's own hash is checked and the boot
  // partition is set.
  Writing,
  // The slot is armed. The device has not restarted yet; nothing has been
  // verified.
  Armed,
  Failed,
};

struct Progress {
  Phase phase = Phase::Idle;
  // -1 when the feeder had no Content-Length and the size is genuinely
  // unknown. A handler must render that as work-in-progress rather than
  // inventing a figure.
  int percent = -1;
  // Read out of the image's own descriptor, never declared by whoever sent it:
  // this string is what a person reads before deciding to install, and a
  // version supplied by the pusher is a version an attacker chooses. Empty
  // until the prefix has been judged.
  const char* version = "";
  // Short ASCII, set alongside Failed.
  const char* message = "";
};

// Null is the default and is a no-op. A device that wants no progress
// reporting sets nothing and pays nothing — see the README.
void set_progress_handler(void (*handler)(const Progress&));

// Publishes through that handler, or does nothing if none is set.
//
// Exposed rather than private to Session because a feeder that failed before
// Session ever existed — a download that could not reach the host — still
// needs to be able to say so.
//
// LIFETIME: `version` and `message` are only valid for the duration of the
// call. They point at storage owned by the caller's Session or string
// literals, so a handler that keeps either must copy it. This is deliberate:
// this runs on the writing task and an allocation per publish buys nothing.
void publish_progress(const Progress& progress);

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
