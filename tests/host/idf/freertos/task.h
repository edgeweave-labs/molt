#pragma once
#include "freertos/FreeRTOS.h"
#define tskIDLE_PRIORITY 0
typedef void (*TaskFunction_t)(void*);
BaseType_t xTaskCreate(TaskFunction_t task, const char* name, uint32_t stack, void* argument,
                       UBaseType_t priority, void* handle);
void vTaskDelete(void* task);
TickType_t xTaskGetTickCount(void);
