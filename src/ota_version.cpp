#include "molt/ota_version.hpp"

#include <cctype>
#include <cstdint>
#include <limits>

namespace molt::ota {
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

bool drop_end(std::string& text, const std::string& end) {
  if (text.size() < end.size() || text.compare(text.size() - end.size(), end.size(), end) != 0) return false;
  text.resize(text.size() - end.size());
  return true;
}

// What tells releases with the same three numbers apart: the text behind the
// numbers, less what only says how it was built.
struct Suffix {
  std::string release;   // "-rc1", or a fourth component
  std::string metadata;  // behind a '+'
};

Suffix suffix_of(std::string text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
  // git describe: "-dirty" for a changed tree, "-0-g<hash>" for the tag itself.
  // "-5-g<hash>" is five commits later, and so another build than the tag's.
  (void)drop_end(text, "-dirty");
  const std::size_t hash = text.rfind("-0-g");
  if (hash != std::string::npos && hash + 4 < text.size() &&
      text.find_first_not_of("0123456789abcdef", hash + 4) == std::string::npos) {
    text.resize(hash);
  }
  const std::size_t plus = text.find('+');
  if (plus == std::string::npos) return {text, {}};
  return {text.substr(0, plus), text.substr(plus + 1)};
}

}  // namespace

int compare_versions(const std::string& a, const std::string& b) {
  std::size_t ia = 0;
  std::size_t ib = 0;
  return compare_components(a, ia, b, ib);
}

bool is_release_of_image(const std::string& release, const std::string& image_version) {
  std::size_t ia = 0;
  std::size_t ib = 0;
  if (compare_components(release, ia, image_version, ib) != 0) return false;
  const Suffix a = suffix_of(release.substr(ia));
  const Suffix b = suffix_of(image_version.substr(ib));
  if (a.release == b.release &&
      (a.metadata.empty() || b.metadata.empty() || a.metadata == b.metadata)) {
    return true;
  }
  // All of the room is used, so this may be the beginning of a longer one.
  constexpr std::size_t kImageVersionRoom = 31;
  if (image_version.size() < kImageVersionRoom) return false;
  const std::string beginning = image_version.substr(start_of_digits(image_version));
  return release.compare(start_of_digits(release), beginning.size(), beginning) == 0;
}

const char* why_not_comparable(const std::string& candidate, const std::string& running) {
  if (!is_version(running)) return "Cannot check for updates: the running firmware has no version number";
  if (!is_version(candidate)) return "Cannot check for updates: the release has no version number";
  return nullptr;
}

bool is_newer(const std::string& candidate, const std::string& running) {
  // A version with no digits at all parses as 0.0.0, which would read as
  // "newer" against nothing and equal against 0.0.0. Reject both inputs
  // outright instead of letting a garbage tag drive an install.
  if (why_not_comparable(candidate, running) != nullptr) return false;
  return compare_versions(candidate, running) > 0;
}

}  // namespace molt::ota
