#include "molt/ota_confirm.hpp"

#include <atomic>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace molt::ota {
namespace {

constexpr char kTag[] = "ota";

// One variable, so that an answer is one step: it either lands on the offer that
// is waiting at that moment or nowhere, and only the first one counts.
enum class State : uint8_t { Idle, Waiting, Accepted, Rejected, Closing };
std::atomic<State> g_state{State::Idle};
SemaphoreHandle_t g_answered = nullptr;  // only says "look at g_state"
void (*g_prompt)(bool, const std::string&, const std::string&) = nullptr;

}  // namespace

void set_confirm_prompt_handler(void (*handler)(bool, const std::string&,
                                                const std::string&)) {
  g_prompt = handler;
}

bool confirm_pending() { return g_state.load() == State::Waiting; }

ConfirmResult request_confirm(const std::string& peer,
                              const std::string& version,
                              uint32_t timeout_ms) {
  State expected = State::Idle;
  if (!g_state.compare_exchange_strong(expected, State::Closing)) {
    ESP_LOGW(kTag, "a confirmation is already pending; rejecting %s",
             peer.c_str());
    return ConfirmResult::Rejected;
  }
  // From here on this call owns everything below. The semaphore is made after
  // that point: two first callers must not each make one.
  if (g_answered == nullptr) g_answered = xSemaphoreCreateBinary();
  if (g_answered == nullptr) {
    g_state.store(State::Idle);
    return ConfirmResult::Rejected;
  }
  g_state.store(State::Waiting);
  if (g_prompt != nullptr) g_prompt(true, peer, version);
  ESP_LOGW(kTag, "update offered by %s (version %s); waiting for a local answer",
           peer.c_str(), version.empty() ? "unknown" : version.c_str());

  // In 64 bits: pdMS_TO_TICKS overflows at a little over an hour.
  const uint64_t ticks = static_cast<uint64_t>(timeout_ms) * configTICK_RATE_HZ / 1000;
  const TickType_t limit = ticks < portMAX_DELAY ? static_cast<TickType_t>(ticks) : portMAX_DELAY - 1;
  const TickType_t started = xTaskGetTickCount();
  while (g_state.load() == State::Waiting) {
    // The semaphore may still carry the signal of an answer to an earlier
    // offer; the state then says this one is not answered yet.
    const TickType_t waited = xTaskGetTickCount() - started;
    if (waited >= limit || xSemaphoreTake(g_answered, limit - waited) != pdTRUE) break;
  }
  // Closed for answers now, but not free yet: the prompt has to be gone before
  // another offer may show its own.
  const State answer = g_state.exchange(State::Closing);
  if (g_prompt != nullptr) g_prompt(false, {}, {});
  g_state.store(State::Idle);
  const bool signalled = answer != State::Waiting;
  const bool accepted = answer == State::Accepted;

  if (!signalled) {
    ESP_LOGW(kTag, "update offer from %s timed out unanswered", peer.c_str());
    return ConfirmResult::TimedOut;
  }
  ESP_LOGW(kTag, "update offer from %s %s", peer.c_str(),
           accepted ? "accepted" : "rejected");
  return accepted ? ConfirmResult::Accepted : ConfirmResult::Rejected;
}

void answer_confirm(bool accepted) {
  State expected = State::Waiting;
  if (g_state.compare_exchange_strong(expected, accepted ? State::Accepted : State::Rejected)) {
    xSemaphoreGive(g_answered);
  }
}

}  // namespace molt::ota
