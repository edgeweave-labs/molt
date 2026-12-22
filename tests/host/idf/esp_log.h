#pragma once
#include <stdarg.h>
#include <stdint.h>
// Arguments are evaluated and the format checked, nothing is printed.
#ifdef __cplusplus
extern "C" {
#endif
__attribute__((format(printf, 2, 3))) void fake_log(const char* tag, const char* format, ...);
uint32_t esp_log_timestamp(void);
typedef int (*vprintf_like_t)(const char*, va_list);
vprintf_like_t esp_log_set_vprintf(vprintf_like_t func);
#ifdef __cplusplus
}
#endif
#define ESP_LOGE(tag, ...) fake_log(tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) fake_log(tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) fake_log(tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) fake_log(tag, __VA_ARGS__)
