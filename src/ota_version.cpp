#include "molt/ota_version.hpp"

#include <cctype>
#include <cstdint>
#include <limits>

namespace ota {
namespace {

// Reads the next dotted component starting at `index`, advancing past it and
// any single separator. Stops at the first non-digit, so a "-rc1" or "+build"
// suffix simply ends the numeric part rather than corrupting it.
//
// Any number of digits: what does not fit is the largest value there is.
// Wrapping could make a version compare as older than it is, and dropping
// digits would make two of them equal.
std::uint64_t next_component(const std::string& text, std::size_t& index) {
  constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
  std::uint64_t value = 0;
  while (index < text.size() && std::isdigit(static_cast<unsigned char>(text[index]))) {
    const std::uint64_t digit = static_cast<std::uint64_t>(text[index] - '0');
    value = value > (kMax - digit) / 10 ? kMax : value * 10 + digit;
    ++index;
  }
  if (index < text.size() && text[index] == '.') ++index;
  return value;
}

std::size_t start_of_digits(const std::string& text) {
  // Skips a leading "v"/"V" and any surrounding space, so a GitHub tag_name
  // ("v0.2.0") compares against an app descriptor version ("0.2.0").
  std::size_t index = 0;
  while (index < text.size() &&
         std::isspace(static_cast<unsigned char>(text[index]))) {
    ++index;
  }
  if (index < text.size() && (text[index] == 'v' || text[index] == 'V')) ++index;
  return index;
}

// Whether `text` starts with a number that ends like one. "0bdcc81" does not:
// it is a commit hash, which is what PROJECT_VER is in a repository without tags.
bool is_version(const std::string& text) {
  std::size_t index = start_of_digits(text);
  const std::size_t first = index;
  while (index < text.size() && std::isdigit(static_cast<unsigned char>(text[index]))) ++index;
  return index > first &&
         (index == text.size() || !std::isalpha(static_cast<unsigned char>(text[index])));
}

}  // namespace

namespace {

// compare_versions, leaving the indices behind what was compared.
int compare_components(const std::string& a, std::size_t& ia, const std::string& b,
                       std::size_t& ib) {
  ia = start_of_digits(a);
  ib = start_of_digits(b);
  // Three passes: major.minor.patch. A fourth dotted component, if either
  // string has one, is left unread past this point and never enters the
  // comparison - see compare_versions's declaration in ota_version.hpp for
  // what that silently does to a caller whose scheme has one.
  for (int component = 0; component < 3; ++component) {
    const std::uint64_t va = next_component(a, ia);
    const std::uint64_t vb = next_component(b, ib);
    if (va != vb) return va < vb ? -1 : 1;
  }
  return 0;
}

std::string without_trailing_space(std::string text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
  return text;
}

}  // namespace

int compare_versions(const std::string& a, const std::string& b) {
  std::size_t ia = 0;
  std::size_t ib = 0;
  return compare_components(a, ia, b, ib);
}

bool same_release(const std::string& a, const std::string& b) {
  std::size_t ia = 0;
  std::size_t ib = 0;
  return compare_components(a, ia, b, ib) == 0 &&
         without_trailing_space(a.substr(ia)) == without_trailing_space(b.substr(ib));
}

bool is_release_of_image(const std::string& release, const std::string& image_version) {
  constexpr std::size_t kImageVersionRoom = 31;
  if (image_version.size() < kImageVersionRoom) return same_release(release, image_version);
  const std::string whole = release.substr(start_of_digits(release));
  const std::string beginning = image_version.substr(start_of_digits(image_version));
  return whole.compare(0, beginning.size(), beginning) == 0;
}

bool is_newer(const std::string& candidate, const std::string& running) {
  // A version with no digits at all parses as 0.0.0, which would read as
  // "newer" against nothing and equal against 0.0.0. Reject both inputs
  // outright instead of letting a garbage tag drive an install.
  if (!is_version(candidate) || !is_version(running)) return false;
  return compare_versions(candidate, running) > 0;
}

}  // namespace ota
