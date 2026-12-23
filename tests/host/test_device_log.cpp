#include "test_support.hpp"

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include <esp_log.h>

#include "molt/remote_log.hpp"

namespace {

int swallow(const char*, va_list) { return 0; }

// What one ESP_LOG call becomes.
__attribute__((format(printf, 1, 2))) void log_line(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const vprintf_like_t hook = esp_log_set_vprintf(swallow);
  esp_log_set_vprintf(hook);
  hook(format, args);
  va_end(args);
}

std::vector<std::string> lines() {
  static char text[8192];
  molt_logline out[32];
  molt_logread result;
  EXPECT_TRUE(molt::remote_log::read(false, 0, 0, 32, text, sizeof(text), out, 32, &result));
  std::vector<std::string> all;
  for (std::uint32_t i = 0; i < result.count; ++i) all.emplace_back(text + out[i].off, out[i].len);
  return all;
}

}  // namespace

// 256 bytes is where the copy of a line ends. Wherever in the line that falls,
// the next line is a line of its own.
HOST_TEST(remote_log_keeps_the_line_after_a_very_long_one) {
  esp_log_set_vprintf(swallow);
  EXPECT_TRUE(molt::remote_log::install(8192));
  for (std::size_t length = 230; length < 270; ++length) {
    log_line("\033[0;32mI (1) app: %s\033[0m\n", std::string(length, 'x').c_str());
    log_line("%s", "E (2) app: this one ");
    log_line("%s\n", "matters");
    const std::vector<std::string> all = lines();
    EXPECT_EQ(all.back(), "E (2) app: this one matters");
    EXPECT_EQ(all[all.size() - 2].substr(0, 11), "I (1) app: ");
  }
}
