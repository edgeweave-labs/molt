// The FreeRTOS calls Molt makes, on std::thread. One tick is one millisecond.
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <pthread.h>
#include <unistd.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

struct FakeSemaphore {
  std::mutex mutex;
  std::condition_variable given;
  bool available = false;
};

SemaphoreHandle_t xSemaphoreCreateBinary(void) { return new FakeSemaphore; }
void vSemaphoreDelete(SemaphoreHandle_t semaphore) { delete semaphore; }

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks) {
  std::unique_lock<std::mutex> lock(semaphore->mutex);
  const auto ready = [&] { return semaphore->available; };
  if (ticks == portMAX_DELAY) {
    semaphore->given.wait(lock, ready);
  } else if (!semaphore->given.wait_for(lock, std::chrono::milliseconds(ticks), ready)) {
    return pdFALSE;
  }
  semaphore->available = false;
  return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore) {
  const std::lock_guard<std::mutex> lock(semaphore->mutex);
  if (semaphore->available) return pdFALSE;
  semaphore->available = true;
  semaphore->given.notify_one();
  return pdTRUE;
}

namespace {
SemaphoreHandle_t task_over() {
  static SemaphoreHandle_t over = xSemaphoreCreateBinary();
  return over;
}
}  // namespace

// Runs the task to its end before returning: enough for what Molt starts.
BaseType_t xTaskCreate(TaskFunction_t task, const char*, uint32_t, void* argument, UBaseType_t, void*) {
  task_over();
  pthread_t thread;
  struct Start {
    TaskFunction_t task;
    void* argument;
  };
  static Start start;  // one at a time
  start = {task, argument};
  const auto run = [](void*) -> void* {
    start.task(start.argument);
    return nullptr;
  };
  if (pthread_create(&thread, nullptr, run, nullptr) != 0) return pdFALSE;
  pthread_detach(thread);
  xSemaphoreTake(task_over(), portMAX_DELAY);
  return pdPASS;
}

// As on the device, it does not come back and nothing on the stack is destroyed.
void vTaskDelete(void*) {
  xSemaphoreGive(task_over());
  for (;;) pause();
}

TickType_t xTaskGetTickCount(void) {
  static const auto start = std::chrono::steady_clock::now();
  return static_cast<TickType_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - start).count());
}
