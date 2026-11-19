#include "molt/remote_log.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>

namespace remote_log {
namespace {

molt_logring g_ring;
bool g_installed = false;
vprintf_like_t g_previous = nullptr;
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

// One ESP_LOG call is one vprintf call; a line longer than this loses its
// tail in the copy only (the serial output is formatted separately and is
// complete). MOLT_LOG_MAX_LINE already cuts the stored line shorter than
// this, so nothing the ring would have kept is lost to this limit.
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
    molt_logring_write(&g_ring, line,
                       static_cast<std::size_t>(n) < sizeof(line)
                           ? static_cast<std::size_t>(n)
                           : sizeof(line) - 1);
  }
  return g_previous != nullptr ? g_previous(format, args)
                               : vprintf(format, args);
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
  molt_logring_set_lock(&g_ring, lock, unlock, nullptr);
  g_previous = esp_log_set_vprintf(hook);
  g_installed = true;
  return true;
}

bool installed() { return g_installed; }

bool read(bool has_after, uint32_t after, uint32_t epoch, uint32_t max_lines,
          char* text, std::size_t text_cap, molt_logline* out,
          uint32_t out_cap, molt_logread* res) {
  if (!g_installed) return false;
  molt_logring_read(&g_ring, has_after ? 1 : 0, after, epoch, max_lines, text,
                    text_cap, out, out_cap, res);
  return true;
}

}  // namespace remote_log
