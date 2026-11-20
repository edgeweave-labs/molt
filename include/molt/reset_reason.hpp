#pragma once

namespace reset_reason {

// Why the chip started this run, as a short stable name (a string literal, so
// it can be kept and compared): the ESP-IDF esp_reset_reason() value, spelled
//   power_on  external  software  panic  int_wdt  task_wdt  other_wdt
//   deep_sleep  brownout  sdio  usb  jtag  efuse  pwr_glitch  cpu_lockup  unknown
// "power_on" means the chip lost power; "deep_sleep" is a wake from deep sleep
// (the wake source is a separate question: esp_sleep_get_wakeup_cause()).
// Read once at first use; the answer does not change during a run.
const char* name();

}  // namespace reset_reason
