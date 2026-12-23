#include "molt/remote_log.hpp"

#include "molt/reset_reason.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>

namespace molt::remote_log {
namespace {

molt_logring g_ring;
bool g_installed = false;
std::uint32_t g_boots = 0;
vprintf_like_t g_previous = nullptr;
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

// One ESP_LOG call is one vprintf call; a line longer than this loses its
// tail in the copy only (the serial output is formatted separately and is
// complete). MOLT_LOG_MAX_LINE already cuts the stored line shorter than
// this, so of that line nothing the ring would have kept is lost. The '\n' at
// its end is, so hook() puts it back: without it the next line would count as
// more of this one and be dropped.
constexpr std::size_t kFormatBytes = 256;

void lock(void*) { portENTER_CRITICAL(&g_mux); }
void unlock(void*) { portEXIT_CRITICAL(&g_mux); }

// Must not log anything itself: that would recurse into this very hook.
int hook(const char* format, va_list args) {
  char line[kFormatBytes];
  va_list copy;
  va_copy(copy, args);
  const int n = vsnprintf(line, sizeof(line), format, copy);
  va_end(copy);
  if (n > 0) {
    std::size_t length = static_cast<std::size_t>(n);
    if (length >= sizeof(line)) {
      length = sizeof(line) - 1;
      const std::size_t end = std::strlen(format);
      if (end > 0 && format[end - 1] == '\n') line[length++] = '\n';
    }
    molt_logring_write(&g_ring, line, length);
  }
  return g_previous != nullptr ? g_previous(format, args)
                               : vprintf(format, args);
}

// Only the install functions call this, once the ring is ready.
void hook_up() {
  molt_logring_set_lock(&g_ring, lock, unlock, nullptr);
  g_previous = esp_log_set_vprintf(hook);
  g_installed = true;
}

}  // namespace

bool install(std::size_t ring_bytes) {
  if (g_installed) return true;
  auto* storage = static_cast<uint8_t*>(
      heap_caps_malloc(ring_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (storage == nullptr ||
      molt_logring_init(&g_ring, storage, static_cast<uint32_t>(ring_bytes),
                        esp_random()) != 0) {
    heap_caps_free(storage);
    return false;
  }
  hook_up();
  return true;
}

bool install_persistent(molt_logring_persist* state, std::uint8_t* bytes,
                        std::size_t byte_count) {
  if (g_installed) return true;
  molt_logring_boot boot;
  if (bytes == nullptr ||
      molt_logring_open_persistent(&g_ring, bytes,
                                   static_cast<uint32_t>(byte_count),
                                   esp_random(), state, &boot) != 0) {
    return false;
  }
  hook_up();
  g_boots = boot.boots;
  char line[96];
  const int n = snprintf(line, sizeof(line), "=== boot #%u reset=%s kept=%u ===\n",
                         static_cast<unsigned>(boot.boots), molt::reset_reason::name(),
                         static_cast<unsigned>(boot.lines));
  molt_logring_write(&g_ring, line, static_cast<std::size_t>(n));
  return true;
}

std::uint32_t boot_count() { return g_boots; }

bool installed() { return g_installed; }

bool read(bool has_after, uint32_t after, uint32_t epoch, uint32_t max_lines,
          char* text, std::size_t text_cap, molt_logline* out,
          uint32_t out_cap, molt_logread* res) {
  if (!g_installed) return false;
  molt_logring_read(&g_ring, has_after ? 1 : 0, after, epoch, max_lines, text,
                    text_cap, out, out_cap, res);
  return true;
}

}  // namespace molt::remote_log
