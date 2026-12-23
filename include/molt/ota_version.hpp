#pragma once

#include <string>

namespace molt::ota {

// Compares two dotted numeric versions, tolerating a leading "v" and any
// trailing suffix (so "v1.2.3" and "1.2.3-rc1" both parse). Missing components
// count as zero, making "1.2" and "1.2.0" equal.
//
// Reads at most three components - major.minor.patch - and stops. A fourth
// component, if either string has one, is never read and never compared:
// "1.2.3.4" and "1.2.3.9" compare equal. There is no error for this, so a
// caller that encodes something meaningful (e.g. a build number) in a fourth
// component will silently get no ordering from it - see is_newer below for
// what that costs in practice.
//
// Returns <0 when a is older, 0 when equal, >0 when a is newer.
int compare_versions(const std::string& a, const std::string& b);

// True when `candidate` is strictly newer than `running`.
//
// This is the only thing standing between a periodic update check and an
// endless reflash loop: the image validator deliberately does not gate on
// version - re-flashing the installed build by hand is a legitimate rescue -
// so an automated path has to decide for itself, and "not older" is not good
// enough. Anything unparseable answers false, because the failure mode of a
// false positive here is a device that reinstalls the same firmware forever.
// That includes a commit hash such as "0bdcc81-dirty", even though it starts
// with a digit: a number directly followed by a letter is not a version.
//
// Inherits compare_versions's three-component limit: a difference that only
// shows up in a fourth component is invisible here too. Concretely,
// is_newer("1.2.3.9", "1.2.3.4") answers false, not true - the two compare
// equal at major.minor.patch and the ".9"/".4" tail is never looked at. There
// is no error and no log line; the consumer just never gets offered the
// update. A caller whose build numbers live past the third component needs
// to fold that number into patch, or compare it separately, before trusting
// this.
//
// Nor is a suffix looked at: a device on 2.0.0-rc1 is not offered 2.0.0, nor
// 2.0.0-rc2. A suffix does not say reliably which build is newer ("-dirty" and
// "-5-g0bdcc81" come after the tag, "-rc1" before it), and guessing wrong is that
// reinstall loop again. Give the final release a number of its own, or install
// it by hand.
bool is_newer(const std::string& candidate, const std::string& running);

// Null when is_newer can compare the two, else an ASCII sentence that says why its
// answer is false whatever the server offers. A project without a version tag is
// in that state for good: PROJECT_VER is then a commit hash.
const char* why_not_comparable(const std::string& candidate, const std::string& running);

// True when `image_version`, read from an image, is that of the release a server
// calls `release`. The one rule for this; the two are often not the same text:
//
//   same      v1.2 and 1.2.0; 2.0.0 and 2.0.0-dirty, 2.0.0-0-g0bdcc81 (both from
//             git describe) or 2.0.0+b7, on either side
//   not same  2.0.0 and 2.0.0-rc1; 2.0.0 and 2.0.0-5-g0bdcc81 (a later commit);
//             2.0.0+b7 and 2.0.0+b8; 1.2.3.4 and 1.2.3.5
//
// An image has room for 31 characters of its version (esp_app_desc_t). When it uses
// all of them, a release that begins with them is the same too.
bool is_release_of_image(const std::string& release, const std::string& image_version);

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
