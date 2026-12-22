#pragma once
#include <stddef.h>
#define SPI_FLASH_CACHE2PHYS_FAIL ((size_t)-1)
#ifdef __cplusplus
extern "C" {
#endif
size_t spi_flash_cache2phys(const void* cached);
#ifdef __cplusplus
}
#endif
#define ESP_ERR_FLASH_OP_FAIL (ESP_ERR_FLASH_BASE + 1)  // spi_flash_mmap.h gets it from esp_flash_err.h
