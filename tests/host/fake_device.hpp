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
// app_update/esp_ota_ops.c runs on top of it unmodified, so what the otadata
// looks like after an update is ESP-IDF's answer and not this file's.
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

// Lays the table out in blank flash.
void new_device(const std::vector<Slot>& table);
// factory (when factory_bytes > 0), ota_0, ota_1 and otadata.
void new_device(std::uint32_t factory_bytes, std::uint32_t ota_bytes);

// A well-formed application image of exactly `bytes`.
std::vector<std::uint8_t> image(const std::string& version, std::size_t bytes = 4096);
// Writes an image as a serial flash tool would.
void flash(const char* label, const std::vector<std::uint8_t>& bytes);

enum class End {
  Returned,    // the application ran to its end (and then was reset)
  Restarted,   // esp_restart()
  PowerLost,   // at the flash operation power_cut_at named
  NoBootableImage,
};
struct Boot {
  End end;
  std::string slot;     // what the bootloader started
  std::string version;  // of the image in that slot
  int flash_operations;
};
// Runs the bootloader, then `app` in the image it chose. `power_cut_at` counts
// from 1; the operation it names is cut half way through. An exception in `app`
// (a failed EXPECT) is rethrown here.
Boot boot(const std::function<void()>& app, int power_cut_at = 0);

// Objects made with `new` in this boot and not deleted yet.
long live_allocations();

// The next flash write or erase in this boot, and every later one, fails.
void break_flash(bool broken);
// Only for partitions with this label ("" for all).
void break_flash_of(const char* label);
// Erasing still works, writing does not: what was there is gone.
void break_writes_to(const char* label);

}  // namespace fake
