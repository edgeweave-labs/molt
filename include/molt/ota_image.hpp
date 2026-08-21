#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ota {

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

// ESP_CHIP_ID_ESP32S3. Molt defaults to it because both of its current
// consumers are ESP32-S3 boards, and exposes it because a library that reports
// every other part's image as WrongChip with no way to say otherwise is a trap
// rather than a default.
inline constexpr uint16_t kChipIdEsp32S3 = 0x0009;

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
                               uint16_t expected_chip_id = kChipIdEsp32S3);

// ASCII and short: safe anywhere, a log line, an HTTP response, or a
// display of unknown character coverage.
const char* image_verdict_message(ImageVerdict verdict);

}  // namespace ota
