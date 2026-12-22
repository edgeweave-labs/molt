#pragma once
#include <stdbool.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct esp_flash_t esp_flash_t;
extern esp_flash_t* esp_flash_default_chip;
esp_err_t esp_flash_set_dangerous_write_protection(esp_flash_t* chip, bool protect);
#ifdef __cplusplus
}
#endif
