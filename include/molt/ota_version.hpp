#pragma once

#include <string>

namespace ota {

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
bool is_newer(const std::string& candidate, const std::string& running);

// True when both name the same release: equal in compare_versions, and with the
// same text after it. "v1.2" and "1.2.0" are, "2.0.0-rc1" and "2.0.0" are not,
// nor are "1.2.3.4" and "1.2.3.5".
bool same_release(const std::string& a, const std::string& b);

// same_release for a version read from an image, which has room for 31 characters
// (esp_app_desc_t): of a longer one, only the beginning can be compared.
bool is_release_of_image(const std::string& release, const std::string& image_version);

}  // namespace ota
