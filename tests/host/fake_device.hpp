#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <esp_partition.h>

// An ESP32 seen from above esp_partition: flash that behaves like flash (erase
// sets bits, write only clears them), the bootloader's choice of a slot, and
// boots that can lose power at any flash operation. ESP-IDF's own
// app_update/esp_ota_ops.c and its nvs_flash run on top of it unmodified, so what
// the boot records and stored values look like after an update, or after the
// power went, is ESP-IDF's answer and not this file's.
//
// Every boot is a forked child: the flash is shared, everything else (static
// variables included) starts fresh, exactly as after a reset.
namespace fake {

struct Slot {
  const char* label;
  esp_partition_type_t type;
  esp_partition_subtype_t subtype;
  std::uint32_t size;
};

// Lays the table out in blank flash, after a partition for NVS.
void new_device(const std::vector<Slot>& table);
// factory (when factory_bytes > 0), ota_0, ota_1 and otadata.
void new_device(std::uint32_t factory_bytes, std::uint32_t ota_bytes);

// A well-formed application image of exactly `bytes`. Another `build` is another
// image of the same version.
std::vector<std::uint8_t> image(const std::string& version, std::size_t bytes = 4096, int build = 0);
// Writes an image as a serial flash tool would.
void flash(const char* label, const std::vector<std::uint8_t>& bytes);
// Changes one bit past the header: the image can no longer be loaded.
void damage(const char* label);
// The version in the image header at the start of a partition.
std::string version_in(const char* label);

enum class End {
  Returned,    // the application ran to its end (and then was reset)
  Restarted,   // esp_restart()
  PowerLost,   // at the point power_cut_at named
  NoBootableImage,
};
struct Boot {
  End end;
  std::string slot;     // what the bootloader started, empty if it did not get there
  std::string version;  // of the image in that slot
  int cut_points;       // how many this boot went past
};
// Runs the bootloader, starts NVS, then runs `app` in the image it chose.
// `power_cut_at` counts from 1, over everything that writes, the bootloader
// included: each flash operation can be cut off just before it starts (which is
// after the one before it finished) and half way through. An exception in `app` (a
// failed EXPECT) is rethrown here.
Boot boot(const std::function<void()>& app, int power_cut_at = 0);

// For the boots that follow: the application does not call nvs_flash_init().
void start_without_nvs(bool without);

// Objects made with `new` in this boot and not deleted yet.
long live_allocations();

// The next flash write or erase in this boot, and every later one, fails.
void break_flash(bool broken);
// Only for partitions with this label ("" for all).
void break_flash_of(const char* label);
// Erasing still works, writing does not: what was there is gone.
void break_writes_to(const char* label);
// Reading fails, for the rest of this boot ("" for none).
void break_reads_of(const char* label);

}  // namespace fake
