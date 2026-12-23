#include "molt/ota_progress.hpp"

namespace molt::ota {
namespace {

// A plain function pointer, set once during startup from a single init path.
// Not atomic and not guarded: registration happens before any feeder runs, and
// a mutex here would be protecting against a caller that does not exist.
void (*g_progress_handler)(const Progress&) = nullptr;

}  // namespace

void set_progress_handler(void (*handler)(const Progress&)) {
  g_progress_handler = handler;
}

void publish_progress(const Progress& progress) {
  if (g_progress_handler != nullptr) g_progress_handler(progress);
}

}  // namespace molt::ota
