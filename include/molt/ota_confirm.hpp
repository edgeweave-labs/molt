#pragma once

#include <cstdint>
#include <string>

namespace molt::ota {

// A network push waits here for someone with access to the device to accept
// it.
//
// The upload endpoint listens whenever the device is on the network, so
// nothing has to happen locally to make a push possible - but a device that
// reflashes itself because a request arrived is a device anyone on the LAN
// can reflash. This module makes that authorisation deliberately out-of-band
// from the network request: it blocks on a call to answer_confirm() that
// only something with local access to the device can trigger, however a
// consumer chooses to wire that up. On the origin board (ESP32-S3-RLCD-4.2)
// that was physical: the display showed what was being offered and two
// buttons answered.
//
// Nothing is erased and nothing is written while this is pending. A rejection
// or a timeout leaves the running firmware untouched.
enum class ConfirmResult : uint8_t {
  Accepted,
  Rejected,
  TimedOut,
};

// Blocks the calling task - normally whatever is handling the incoming push
// request - until answered or the timeout elapses. `peer` is shown on the
// prompt so the answer is about a specific request rather than an abstract
// one.
//
// One at a time: a second call while another is pending is rejected outright
// rather than queued, so two pushes cannot race for one confirmation.
ConfirmResult request_confirm(const std::string& peer,
                              const std::string& version,
                              uint32_t timeout_ms);

// True while a prompt is pending an answer. A caller's local-input handling
// checks this to know whether an accept or reject arriving right now means
// anything.
bool confirm_pending();

// Answers the pending prompt. Called from whatever local-input path a
// consumer wires up to it (on the origin board, the LVGL thread on a button
// event); a no-op when nothing is pending. The first answer counts: a second
// one for the same prompt changes nothing.
void answer_confirm(bool accepted);

// Set once at startup, to whatever puts the prompt in front of a person and
// takes it away again. Same indirection as the progress handler: the ota
// component must not depend on whatever owns display or application state in
// a consumer's firmware.
void set_confirm_prompt_handler(void (*handler)(bool showing,
                                                const std::string& peer,
                                                const std::string& version));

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
