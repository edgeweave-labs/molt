#pragma once

// sdkconfig.h only exists inside an ESP-IDF build. The host tests compile these
// same headers with no IDF around them, so the include has to be optional --
// and the fallback below is what they then use.
#if defined(__has_include)
#  if __has_include("sdkconfig.h")
#    include "sdkconfig.h"   // CONFIG_IDF_FIRMWARE_CHIP_ID
#  endif
#endif

#include <cstddef>
#include <cstdint>
#include <string>

namespace molt::ota {

// Why the upload is being refused. Ordered roughly by how early it is caught.
enum class ImageVerdict : uint8_t {
  Ok,
  // Fewer bytes than the header needs. Not necessarily a bad image - the
  // caller may simply not have enough of it yet.
  TooShort,
  // First byte is not 0xE9. Anything that is not an ESP binary at all - a
  // JPEG, an HTML error page a proxy substituted for the firmware, a
  // truncated download - dies here, on byte one.
  NotAnEspImage,
  // An ESP image built for a different chip.
  WrongChip,
  // An ESP image with no IDF application descriptor: a bootloader, a
  // partition table, or a raw flash dump rather than an app.
  NotAnApplication,
  // A valid ESP32-S3 IDF application, but from some other project.
  WrongProject,
};

struct ImageInfo {
  ImageVerdict verdict = ImageVerdict::TooShort;
  // Populated only when the descriptor was readable; both are worth
  // surfacing to whatever a consumer uses to report status -- a log line, a
  // serial console, a display -- so they are worth extracting even for a
  // rejected image.
  std::string version;
  std::string project_name;
};

// Bytes of the image prefix needed before a verdict can be reached: the
// 24-byte esp_image_header_t, an 8-byte esp_image_segment_header_t, and
// enough of the esp_app_desc_t that follows to reach the end of project_name.
//
// Offsets confirmed against a real built ESP-IDF application binary rather
// than derived from struct arithmetic: magic 0xE9 at 0, chip id at 12,
// descriptor magic 0xABCD5432 at 32, version at 48, project name at 80.
inline constexpr std::size_t kImagePrefixBytes = 112;

// Named chip ids, for a caller that needs to name one explicitly.
inline constexpr uint16_t kChipIdEsp32S3 = 0x0009;
inline constexpr uint16_t kChipIdEsp32C6 = 0x000D;

// The part this firmware was built for.
//
// The default used to be kChipIdEsp32S3, from when both consumers were S3
// boards. That is the wrong default the moment a third board exists: a C6
// build would reject every correct C6 image as WrongChip, and the only clue
// would be a verdict that reads like a corrupt download.
//
// CONFIG_IDF_FIRMWARE_CHIP_ID is what the build system already stamps into the
// image header it produces, so this compares an incoming image against the same
// number the local build would have written -- "an image for this board", with
// no per-board constant to keep in step.
//
// Still a parameter everywhere it is used: a device that deliberately accepts
// another part's image (a jig, a multi-board updater) says so by passing one.
#ifdef CONFIG_IDF_FIRMWARE_CHIP_ID
inline constexpr uint16_t kChipIdThisBuild = CONFIG_IDF_FIRMWARE_CHIP_ID;
#else
inline constexpr uint16_t kChipIdThisBuild = kChipIdEsp32S3;
#endif

// Pure: no flash, no ESP APIs, so the whole decision is host-testable.
//
// Meant to be run on the very first chunk of an upload, before esp_ota_begin
// erases anything. Erasing a whole app slot to discover on the last byte that
// the user picked the wrong file destroys the working spare copy for
// nothing, regardless of how large that slot happens to be on a given
// device's partition table.
//
// Deliberately does NOT compare versions. Re-flashing the version already
// installed is a legitimate recovery move, and a device that refuses it is a
// device you cannot rescue with the image you have on hand.
//
// `expected_project` is the project name this image must carry to be accepted,
// i.e. the name of the firmware that is meant to run here. Callers inside
// firmware pass esp_app_get_description()->project_name — the running image's
// own name — so nothing has to be configured and the check means "the same
// project as what is running".
ImageInfo inspect_image_prefix(const uint8_t* data, std::size_t length,
                               const char* expected_project,
                               uint16_t expected_chip_id = kChipIdThisBuild);

// ASCII and short: safe anywhere, a log line, an HTTP response, or a
// display of unknown character coverage.
const char* image_verdict_message(ImageVerdict verdict);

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
