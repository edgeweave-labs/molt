#pragma once

#include <cstddef>
#include <string>

namespace molt::ota {

// What an update source found. Deliberately source-agnostic: an HTTP manifest
// and a GitHub release both answer with this, so a device swaps one for the
// other without anything downstream noticing. This is why neither is an
// interface with one implementation -- two free functions returning the same
// type is the whole seam.
struct ReleaseInfo {
  // About the request, not the answer. True means "we got a usable reply",
  // including a reply that says there is nothing new.
  bool ok = false;
  std::string version;
  std::string firmware_url;
  // True only when `version` parsed and is strictly newer than what is
  // running. Never inferred from the tag merely differing. The two checks below
  // also answer false for a release this device has rejected (molt::ota::last_update), or
  // an unattended device would install it for ever.
  bool update_available = false;
  // ASCII, safe to log or render.
  std::string message;
  // Already run through sanitize_release_notes: ASCII-only, truncated. Empty
  // whenever the source carried none or it was not renderable, which reads as
  // "no notes", never as a failed request.
  std::string notes;
};

// Budget for `notes`. Short on purpose: this is a line beside an update
// message, not a changelog.
inline constexpr std::size_t kMaxNotesChars = 80;

// Pure. Parses a firmware manifest body and decides whether it offers an
// update over `running_version`.
//
// Returns false when the body is not a manifest that could be acted on: not
// JSON, not an object, missing or wrongly typed version or url, or a url that
// is not https. Returns true with `update_available` false when the manifest
// is fine and simply offers nothing newer -- the two are different answers and
// a caller must be able to tell them apart.
bool parse_manifest(const char* json, const char* running_version,
                    ReleaseInfo& out);

#ifndef MOLT_HOST_BUILD
// Fetches `url` and runs parse_manifest over the body. The manifest is
// expected to be {"version": ..., "url": ..., "notes": ...}.
//
// Read-only: it never installs anything. Handing the returned firmware_url to
// pull_from_url is a separate, deliberate step, so a check cannot become an
// unattended reflash by accident.
//
// `url` must be https, and so must every redirect: the manifest decides which
// firmware is installed. The body may have up to 4096 bytes.
//
// Blocking; holds a TLS session and a response buffer.
ReleaseInfo check_http_manifest(const char* url);

// Turns `update_available` off when `info` is the release this device rejected
// (molt::ota::last_update; which names mean the same release: is_release_of_image). Both
// checks here do this; a source of your own should too.
void withhold_rejected_release(ReleaseInfo& info);

// The same answer from a GitHub repository's latest release.
//
// `owner_repo` is "owner/name". `asset_suffix` selects the firmware attachment
// by filename suffix. Both are arguments rather than Kconfig so a project
// passes what it already configured, in its own convention.
//
// Unauthenticated, so it reads public repositories only and is rate-limited
// per source address.
ReleaseInfo check_github_release(const char* owner_repo,
                                 const char* asset_suffix);
#endif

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
