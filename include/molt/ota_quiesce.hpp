#pragma once

#include <cstddef>

namespace molt::ota {

// Fixed capacity, no dynamic allocation. Four is not arbitrary: the RLCD-4.2
// board this was extracted from registers two (its audio and AirPlay modules),
// and four leaves room for a device with roughly twice that much hardware to
// put somewhere safe without needing revisiting. register_quiesce_hook()
// enforces the bound rather than assuming callers count.
inline constexpr int kMaxQuiesceHooks = 4;

// Called on the task that is about to write firmware, immediately before
// esp_ota_begin(), so a module can put its hardware somewhere safe first.
//
// The incident this exists for, on the RLCD-4.2 board this was extracted
// from: a push sent while AirPlay was playing produced loud noise from the
// speaker and then failed. The mechanism was the amplifier being left
// enabled with an undriven input - the amplifier's enable GPIO had to drop
// *before* the codec stopped being fed, and a hook that only stopped feeding
// the codec would have reproduced the exact fault it was added to prevent.
// (See the quiescing design note in the RLCD-4.2 project for the full
// writeup; Molt itself carries no docs/ directory.) The general lesson - order
// matters when a hook is shutting down hardware that can be left in a bad
// state by stopping things in the wrong sequence - applies to any module a
// consumer registers here, not just audio.
//
// Contract:
//   - Runs synchronously, on the writer's task, before the first erase.
//   - Must return promptly. kQuiesceBudgetMs below is the whole budget for
//     every hook together, and a hook that overruns it does not delay the
//     write - it is simply still running when the write begins, which is
//     worse for that module than returning early.
//   - Must not start network I/O. The socket the firmware is arriving on is
//     the one thing that must keep working.
//   - Must be safe to call when the module is idle, and safe to call twice:
//     a retried push calls every hook again.
using QuiesceHook = void (*)();

// Registers a hook. Returns false when the table is full or `hook` is null,
// rather than silently dropping it - a module whose quiesce never runs is
// exactly the state this component exists to prevent, so it must be able to
// find out at registration time.
//
// Not thread-safe and not meant to be: registration happens once per module
// during startup, from a single init path, the same pattern a consumer
// typically already uses to wire up its other init-time registries.
bool register_quiesce_hook(QuiesceHook hook);

// How many hooks are registered. For tests and for the log line that says
// what was quiesced, so a push that quiesced nothing is visible as such.
int quiesce_hook_count();

// Runs every registered hook in registration order, and returns how many were
// called. Safe to call with none registered.
//
// This runs before esp_ota_begin, with no inverse: there is no
// un-quiesce/resume hook, and this file defines none. If esp_ota_begin then
// fails -- a bad slot, the rollback guard refusing a new write while the
// running image is still unconfirmed, a flash error -- every hook has
// already run and the running firmware carries on with its hardware left
// quiesced, because nothing tells it the write never started. A consumer
// that cares about that today has to notice the failure itself (through the
// progress handler or the caller's own return path) and put its hardware
// back the way it wants. No un-quiesce hook is added here speculatively --
// add one if and when a consumer actually registers a hook and needs it.
//
// The budget is advisory by construction. A hook is a plain synchronous call,
// so a hook that hangs cannot be interrupted from here - and a slow hook must
// never be allowed to prevent the write, because the write is the recovery
// path for broken firmware. What this function can do, and does, is
// refuse to *start* further hooks once the budget is spent, and log the
// overrun so a module that misbehaves is named rather than merely suspected.
// Bounding a single hook would need a task per hook and the ability to abandon
// one mid-call; that is not worth its own failure modes for two callbacks whose
// whole job is to drop a GPIO and close a socket.
int run_quiesce_hooks();

// Total budget for all hooks together. Sized against what the registered ones
// actually do: audio's closes a stream, which writes a short trailing silence
// and waits out one I2S drain, and airplay's tears down an RTSP session. Both
// are tens of milliseconds; 500 ms is generous enough that hitting it means
// something is wrong rather than merely slow.
inline constexpr int kQuiesceBudgetMs = 500;

// Test seam. Clears the table so a host test can register into a known state;
// never called by firmware.
void reset_quiesce_hooks_for_test();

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
