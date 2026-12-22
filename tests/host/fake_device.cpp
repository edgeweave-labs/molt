#include "fake_device.hpp"

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>

#include <esp_app_desc.h>
#include <esp_flash_partitions.h>
#include <esp_system.h>
#include <nvs_flash.h>

extern "C" {
#include <bootloader_common.h>
#include <esp_flash.h>
#include <esp_flash_encrypt.h>
#include <esp_image_format.h>
#include <esp_log.h>
#include <spi_flash_mmap.h>
}

extern "C" {
esp_err_t esp_partition_read(const esp_partition_t*, size_t, void*, size_t);
esp_err_t esp_partition_write(const esp_partition_t*, size_t, const void*, size_t);
esp_err_t esp_partition_erase_range(const esp_partition_t*, size_t, size_t);
}

namespace {

constexpr std::uint32_t kSector = 4096;
constexpr std::uint32_t kFlashBytes = 16 * 1024 * 1024;
constexpr int kExitReturned = 10;
constexpr int kExitRestarted = 11;
constexpr int kExitPowerLost = 12;
constexpr int kExitTestFailed = 13;
constexpr int kExitNothingToBoot = 14;

struct Shared {
  std::uint8_t flash[kFlashBytes];
  int operations;
  const esp_partition_t* started;
  char error[2048];
};

Shared* shared() {
  static Shared* memory = static_cast<Shared*>(
      mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE,
           MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  if (memory == MAP_FAILED) throw std::runtime_error("no memory for the flash");
  return memory;
}

std::vector<esp_partition_t> g_table;
const esp_partition_t* g_running = nullptr;
int g_power_cut_at = 0;
bool g_broken = false;
std::string g_broken_label;
bool g_writes_only = false;
std::string g_unreadable_label;
bool g_nvs = true;

bool broken(const esp_partition_t* part) {
  return g_broken && (g_broken_label.empty() || g_broken_label == part->label);
}

// Cut points are counted in half operations: the odd ones lie just before an
// operation, the even ones half way through it.
void power_may_fail_before() {
  if (++shared()->operations == g_power_cut_at) _exit(kExitPowerLost);
}
// True when the operation should be cut in half.
bool power_fails_during() { return ++shared()->operations == g_power_cut_at; }

bool bounds(const esp_partition_t* part, std::size_t offset, std::size_t size) {
  return offset <= part->size && size <= part->size - offset;
}

std::uint32_t fnv(const std::uint8_t* data, std::size_t length) {
  std::uint32_t hash = 2166136261u;
  for (std::size_t i = 0; i < length; ++i) hash = (hash ^ data[i]) * 16777619u;
  return hash;
}

std::uint32_t word(const std::uint8_t* data) {
  std::uint32_t value;
  std::memcpy(&value, data, sizeof(value));
  return value;
}

constexpr std::size_t kLengthOffset = 288;  // just past esp_app_desc_t

// Stands in for esp_image_verify: complete and unaltered, or not.
bool image_is_whole(std::uint32_t address, std::uint32_t slot_bytes) {
  const std::uint8_t* base = shared()->flash + address;
  if (base[0] != 0xE9) return false;
  const std::uint32_t length = word(base + kLengthOffset);
  if (length < kLengthOffset + 8 || length > slot_bytes) return false;
  return word(base + length - 4) == fnv(base, length - 4);
}

const esp_partition_t* find(esp_partition_type_t type, int subtype) {
  for (const esp_partition_t& part : g_table) {
    if (part.type == type && part.subtype == subtype) return &part;
  }
  return nullptr;
}

// bootloader_utility_get_selected_boot_partition, set_actual_ota_seq and
// bootloader_utility_load_boot_image (ESP-IDF bootloader_support), without the
// anti-rollback and deep-sleep branches. Null when nothing could be started.
const esp_partition_t* bootloader() {
  const esp_partition_t* otadata = find(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA);
  const esp_partition_t* factory = find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY);
  int slots = 0;
  while (find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0 + slots) != nullptr) ++slots;
  int start = -1;
  bool blank = false;  // ota_has_initial_contents
  esp_ota_select_entry_t entries[2];
  const auto store = [&](int i) {
    (void)esp_partition_erase_range(otadata, i * kSector, kSector);
    (void)esp_partition_write(otadata, i * kSector, &entries[i], sizeof(entries[i]));
  };
  if (otadata != nullptr) {
    for (int i = 0; i < 2; ++i) (void)esp_partition_read(otadata, i * kSector, &entries[i], sizeof(entries[i]));
    for (int i = 0; i < 2; ++i) {
      if (entries[i].ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
        entries[i].ota_state = ESP_OTA_IMG_ABORTED;
        store(i);
      }
    }
    if ((bootloader_common_ota_select_invalid(&entries[0]) &&
         bootloader_common_ota_select_invalid(&entries[1])) || slots == 0) {
      start = factory != nullptr ? -1 : 0;
      const auto unusable = [](const esp_ota_select_entry_t& entry) {
        return entry.ota_seq == UINT32_MAX || entry.crc != bootloader_common_ota_select_crc(&entry);
      };
      blank = factory == nullptr && unusable(entries[0]) && unusable(entries[1]);
    } else {
      const int active = bootloader_common_get_active_otadata(entries);
      if (active != -1) {
        start = static_cast<int>((entries[active].ota_seq - 1) % slots);
        if (entries[active].ota_state == ESP_OTA_IMG_NEW) {
          entries[active].ota_state = ESP_OTA_IMG_PENDING_VERIFY;
          store(active);
        }
      }
    }
  }
  const auto at = [&](int index) {
    return index < 0 ? factory : find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0 + index);
  };
  std::vector<int> order;
  for (int index = start; index >= -1; --index) order.push_back(index);
  for (int index = start + 1; index < slots; ++index) order.push_back(index);
  for (const int index : order) {
    const esp_partition_t* part = at(index);
    if (part == nullptr || !image_is_whole(part->address, part->size)) continue;
    if (index >= 0 && blank) {
      std::memset(&entries[0], 0xff, sizeof(entries[0]));
      entries[0].ota_seq = static_cast<std::uint32_t>(index) + 1;
      entries[0].ota_state = ESP_OTA_IMG_VALID;
      entries[0].crc = bootloader_common_ota_select_crc(&entries[0]);
      store(0);
    }
    return part;
  }
  return nullptr;
}

}  // namespace

namespace {
std::atomic<long> g_live_allocations{0};
}  // namespace

void* operator new(std::size_t size) {
  void* memory = std::malloc(size);
  if (memory == nullptr) throw std::bad_alloc();
  ++g_live_allocations;
  return memory;
}
void operator delete(void* memory) noexcept {
  if (memory != nullptr) --g_live_allocations;
  std::free(memory);
}
void operator delete(void* memory, std::size_t) noexcept { operator delete(memory); }

namespace fake {

long live_allocations() { return g_live_allocations; }

void new_device(const std::vector<Slot>& table) {
  g_table.clear();
  std::uint32_t address = 0x10000;
  std::vector<Slot> whole = {{"nvs", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, 0x4000}};
  whole.insert(whole.end(), table.begin(), table.end());
  for (const Slot& slot : whole) {
    esp_partition_t part = {};
    part.type = slot.type;
    part.subtype = slot.subtype;
    part.address = address;
    part.size = slot.size;
    part.erase_size = kSector;
    std::snprintf(part.label, sizeof(part.label), "%s", slot.label);
    address += (slot.size + 0xffff) & ~0xffffu;
    if (address > kFlashBytes) throw std::runtime_error("the table does not fit the flash");
    g_table.push_back(part);
  }
  std::memset(shared()->flash, 0xff, address);
}

void new_device(std::uint32_t factory_bytes, std::uint32_t ota_bytes) {
  std::vector<Slot> table = {
      {"otadata", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0x2000}};
  if (factory_bytes > 0) {
    table.push_back({"factory", ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, factory_bytes});
  }
  table.push_back({"ota_0", ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, ota_bytes});
  table.push_back({"ota_1", ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, ota_bytes});
  new_device(table);
}

std::vector<std::uint8_t> image(const std::string& version, std::size_t bytes, int build_number) {
  std::vector<std::uint8_t> out(bytes, 0x5a);
  std::memset(out.data(), 0, kLengthOffset);
  out[0] = 0xE9;
  out[12] = 0x09;
  esp_app_desc_t desc = {};
  desc.magic_word = ESP_APP_DESC_MAGIC_WORD;
  std::snprintf(desc.version, sizeof(desc.version), "%s", version.c_str());
  std::snprintf(desc.project_name, sizeof(desc.project_name), "molt_device_tests");
  // Stands in for the digest of the ELF file: the same for the same build.
  const std::string build = version + "/" + std::to_string(bytes) + "/" + std::to_string(build_number);
  const std::uint32_t digest = fnv(reinterpret_cast<const std::uint8_t*>(build.data()), build.size());
  std::memcpy(desc.app_elf_sha256, &digest, sizeof(digest));
  std::memcpy(out.data() + 32, &desc, sizeof(desc));
  const auto length = static_cast<std::uint32_t>(bytes);
  std::memcpy(out.data() + kLengthOffset, &length, sizeof(length));
  const std::uint32_t check = fnv(out.data(), bytes - 4);
  std::memcpy(out.data() + bytes - 4, &check, sizeof(check));
  return out;
}

void flash(const char* label, const std::vector<std::uint8_t>& bytes) {
  for (const esp_partition_t& part : g_table) {
    if (std::strcmp(part.label, label) != 0) continue;
    if (bytes.size() > part.size) throw std::runtime_error("the image does not fit the slot");
    std::memset(shared()->flash + part.address, 0xff, part.size);
    std::memcpy(shared()->flash + part.address, bytes.data(), bytes.size());
    return;
  }
  throw std::runtime_error("no such partition");
}

void damage(const char* label) {
  for (const esp_partition_t& part : g_table) {
    if (std::strcmp(part.label, label) == 0) shared()->flash[part.address + 2000] ^= 1;
  }
}

std::string version_in(const char* label) {
  for (const esp_partition_t& part : g_table) {
    if (std::strcmp(part.label, label) == 0) {
      return reinterpret_cast<const char*>(shared()->flash + part.address + 48);
    }
  }
  throw std::runtime_error("no such partition");
}

Boot boot(const std::function<void()>& app, int power_cut_at) {
  Boot result{End::NoBootableImage, "", "", 0};
  shared()->operations = 0;
  shared()->started = nullptr;
  shared()->error[0] = '\0';
  std::fflush(nullptr);
  const pid_t child = fork();
  if (child < 0) throw std::runtime_error("fork failed");
  if (child == 0) {
    g_power_cut_at = power_cut_at;
    const bool broken_app_flash = g_broken;
    g_broken = false;  // breaks while the application runs
    g_running = bootloader();
    if (g_running == nullptr) _exit(kExitNothingToBoot);
    shared()->started = g_running;
    try {
      if (g_nvs && nvs_flash_init() != ESP_OK) throw std::runtime_error("NVS did not start");
      g_broken = broken_app_flash;
      app();
    } catch (const std::exception& error) {
      std::snprintf(shared()->error, sizeof(shared()->error), "%s", error.what());
      _exit(kExitTestFailed);
    }
    _exit(kExitReturned);
  }
  int status = 0;
  if (waitpid(child, &status, 0) != child) throw std::runtime_error("waitpid failed");
  if (!WIFEXITED(status)) throw std::runtime_error("the application crashed");
  if (shared()->started != nullptr) {
    result.slot = shared()->started->label;
    result.version = reinterpret_cast<const char*>(shared()->flash + shared()->started->address + 48);
  }
  result.cut_points = shared()->operations;
  switch (WEXITSTATUS(status)) {
    case kExitReturned: result.end = End::Returned; return result;
    case kExitRestarted: result.end = End::Restarted; return result;
    case kExitPowerLost: result.end = End::PowerLost; return result;
    case kExitNothingToBoot: result.end = End::NoBootableImage; return result;
    default: throw std::runtime_error(shared()->error);
  }
}

void start_without_nvs(bool without) { g_nvs = !without; }

void break_flash(bool broken_now) {
  g_broken = broken_now;
  g_broken_label.clear();
  g_writes_only = false;
}

void break_flash_of(const char* label) {
  g_broken = true;
  g_broken_label = label;
  g_writes_only = false;
}

void break_reads_of(const char* label) { g_unreadable_label = label; }

void break_writes_to(const char* label) {
  break_flash_of(label);
  g_writes_only = true;
}

}  // namespace fake

struct esp_partition_iterator_opaque_ {
  esp_partition_type_t type;
  esp_partition_subtype_t subtype;
  std::size_t index;
};

extern "C" {

esp_partition_iterator_t esp_partition_next(esp_partition_iterator_t it) {
  for (++it->index; it->index < g_table.size(); ++it->index) {
    const esp_partition_t& part = g_table[it->index];
    if (part.type == it->type &&
        (it->subtype == ESP_PARTITION_SUBTYPE_ANY || part.subtype == it->subtype)) {
      return it;
    }
  }
  delete it;
  return nullptr;
}

esp_partition_iterator_t esp_partition_find(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                            const char*) {
  return esp_partition_next(new esp_partition_iterator_opaque_{type, subtype, static_cast<std::size_t>(-1)});
}

const esp_partition_t* esp_partition_get(esp_partition_iterator_t it) { return &g_table[it->index]; }
void esp_partition_iterator_release(esp_partition_iterator_t it) { delete it; }

const esp_partition_t* esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                const char* label) {
  const esp_partition_t* part = find(type, subtype);
  return part != nullptr && (label == nullptr || std::strcmp(part->label, label) == 0) ? part : nullptr;
}

const esp_partition_t* esp_partition_verify(const esp_partition_t* partition) { return partition; }

esp_err_t esp_partition_read(const esp_partition_t* part, size_t offset, void* out, size_t size) {
  if (!bounds(part, offset, size)) return ESP_ERR_INVALID_SIZE;
  if (g_unreadable_label == part->label) return ESP_FAIL;
  std::memcpy(out, shared()->flash + part->address + offset, size);
  return ESP_OK;
}

esp_err_t esp_partition_write(const esp_partition_t* part, size_t offset, const void* data, size_t size) {
  if (!bounds(part, offset, size)) return ESP_ERR_INVALID_SIZE;
  if (broken(part)) return ESP_FAIL;
  power_may_fail_before();
  const bool cut = power_fails_during();
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  std::uint8_t* target = shared()->flash + part->address + offset;
  for (size_t i = 0; i < (cut ? size / 2 : size); ++i) target[i] &= bytes[i];
  if (cut) _exit(kExitPowerLost);
  return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t* part, size_t offset, size_t size) {
  if (!bounds(part, offset, size)) return ESP_ERR_INVALID_SIZE;
  if (offset % kSector != 0 || size % kSector != 0) return ESP_ERR_INVALID_ARG;
  if (broken(part) && !g_writes_only) return ESP_FAIL;
  for (size_t done = 0; done < size; done += kSector) {
    power_may_fail_before();
    const bool cut = power_fails_during();
    std::memset(shared()->flash + part->address + offset + done, 0xff, cut ? kSector / 2 : kSector);
    if (cut) _exit(kExitPowerLost);
  }
  return ESP_OK;
}

esp_err_t esp_partition_read_raw(const esp_partition_t* part, size_t offset, void* out, size_t size) {
  return esp_partition_read(part, offset, out, size);
}
esp_err_t esp_partition_write_raw(const esp_partition_t* part, size_t offset, const void* data, size_t size) {
  return esp_partition_write(part, offset, data, size);
}

uint32_t esp_partition_get_main_flash_sector_size(void) { return kSector; }

// The ROM's: CRC-32, reflected, as zlib's.
uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t* data, uint32_t length) {
  crc = ~crc;
  for (uint32_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) != 0 ? 0xEDB88320u : 0);
  }
  return ~crc;
}

esp_err_t esp_partition_copy(const esp_partition_t*, uint32_t, const esp_partition_t*, uint32_t, size_t) {
  return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t esp_partition_mmap(const esp_partition_t* part, size_t offset, size_t size,
                             esp_partition_mmap_memory_t, const void** out, esp_partition_mmap_handle_t* handle) {
  if (!bounds(part, offset, size)) return ESP_ERR_INVALID_SIZE;
  if (g_unreadable_label == part->label) return ESP_FAIL;
  *out = shared()->flash + part->address + offset;
  *handle = 1;
  return ESP_OK;
}
void esp_partition_munmap(esp_partition_mmap_handle_t) {}

esp_err_t esp_image_verify(esp_image_load_mode_t, const esp_partition_pos_t* part, esp_image_metadata_t*) {
  return image_is_whole(part->offset, part->size) ? ESP_OK : ESP_ERR_IMAGE_INVALID;
}
void esp_image_bootloader_offset_set(const uint32_t) {}
esp_err_t esp_partition_table_verify(const esp_partition_info_t*, bool, int*) { return ESP_ERR_INVALID_STATE; }

// As in bootloader_support/src/bootloader_common_loader.c, which cannot be
// compiled here because it also reads the chip's fuses.
uint32_t bootloader_common_ota_select_crc(const esp_ota_select_entry_t* s) {
  return fnv(reinterpret_cast<const std::uint8_t*>(&s->ota_seq), 4);
}
bool bootloader_common_ota_select_invalid(const esp_ota_select_entry_t* s) {
  return s->ota_seq == UINT32_MAX || s->ota_state == ESP_OTA_IMG_INVALID || s->ota_state == ESP_OTA_IMG_ABORTED;
}
bool bootloader_common_ota_select_valid(const esp_ota_select_entry_t* s) {
  return !bootloader_common_ota_select_invalid(s) && s->crc == bootloader_common_ota_select_crc(s);
}
int bootloader_common_select_otadata(const esp_ota_select_entry_t* two, bool* valid, bool max) {
  if (valid[0] && valid[1]) {
    const bool first = max ? two[0].ota_seq >= two[1].ota_seq : two[0].ota_seq <= two[1].ota_seq;
    return first ? 0 : 1;
  }
  return valid[0] ? 0 : valid[1] ? 1 : -1;
}
int bootloader_common_get_active_otadata(esp_ota_select_entry_t* two) {
  bool valid[2] = {bootloader_common_ota_select_valid(&two[0]), bootloader_common_ota_select_valid(&two[1])};
  return bootloader_common_select_otadata(two, valid, true);
}

esp_flash_t* esp_flash_default_chip = nullptr;
esp_err_t esp_flash_set_dangerous_write_protection(esp_flash_t*, bool) { return ESP_OK; }
bool esp_flash_encryption_enabled(void) { return false; }
size_t spi_flash_cache2phys(const void*) { return g_running->address; }

const esp_app_desc_t* esp_app_get_description(void) {
  return reinterpret_cast<const esp_app_desc_t*>(shared()->flash + g_running->address + 32);
}

void esp_restart(void) { _exit(kExitRestarted); }
uint32_t esp_log_timestamp(void) { return 0; }
vprintf_like_t esp_log_set_vprintf(vprintf_like_t func) {
  static vprintf_like_t current = nullptr;
  const vprintf_like_t previous = current;
  current = func;
  return previous;
}
esp_reset_reason_t esp_reset_reason(void) { return ESP_RST_POWERON; }
void fake_log(const char* tag, const char* format, ...) {
  static const bool verbose = std::getenv("MOLT_TEST_LOG") != nullptr;
  if (!verbose) return;
  va_list args;
  va_start(args, format);
  std::printf("  [%s] ", tag);
  std::vprintf(format, args);
  std::printf("\n");
  va_end(args);
}
const char* esp_err_to_name(esp_err_t) { return "error"; }
void _esp_error_check_failed(esp_err_t, const char*, int, const char*, const char*) { std::abort(); }

}  // extern "C"
