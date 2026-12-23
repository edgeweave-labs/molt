#include "test_support.hpp"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "molt/ota_confirm.hpp"

namespace {

std::vector<std::string> g_seen;
std::atomic<int> g_answers_on_show{0};

void prompt(bool showing, const std::string& peer, const std::string&) {
  g_seen.push_back(showing ? "show " + peer : "hide");
}

// Answers from inside the prompt, so no test here depends on timing.
template <bool... kAnswers>
void answering_prompt(bool showing, const std::string&, const std::string&) {
  if (showing) (molt::ota::answer_confirm(kAnswers), ...);
}

molt::ota::ConfirmResult nested_result;
void prompt_that_offers_again(bool showing, const std::string& peer, const std::string& version) {
  prompt(showing, peer, version);
  if (!showing && peer.empty() && g_seen.size() == 2) {
    // Another push arrives while the first prompt is being taken away.
    nested_result = molt::ota::request_confirm("second", "2", 0);
  }
}

}  // namespace

HOST_TEST(confirm_returns_the_answer_or_the_timeout) {
  molt::ota::set_confirm_prompt_handler(answering_prompt<true>);
  EXPECT_TRUE(molt::ota::request_confirm("a", "1", 1000) == molt::ota::ConfirmResult::Accepted);
  molt::ota::set_confirm_prompt_handler(answering_prompt<false>);
  EXPECT_TRUE(molt::ota::request_confirm("a", "1", 1000) == molt::ota::ConfirmResult::Rejected);
  molt::ota::set_confirm_prompt_handler(nullptr);
  EXPECT_TRUE(molt::ota::request_confirm("a", "1", 5) == molt::ota::ConfirmResult::TimedOut);
  EXPECT_TRUE(!molt::ota::confirm_pending());
}

// The first press decides. A second one, on a screen that has not been redrawn
// yet, must not turn a refusal into an installation.
HOST_TEST(confirm_keeps_the_first_answer) {
  molt::ota::set_confirm_prompt_handler(answering_prompt<false, true>);
  EXPECT_TRUE(molt::ota::request_confirm("a", "1", 1000) == molt::ota::ConfirmResult::Rejected);
  molt::ota::set_confirm_prompt_handler(answering_prompt<true, false>);
  EXPECT_TRUE(molt::ota::request_confirm("a", "1", 1000) == molt::ota::ConfirmResult::Accepted);
}

HOST_TEST(confirm_answer_with_nothing_pending_is_not_kept_for_the_next_offer) {
  molt::ota::set_confirm_prompt_handler(nullptr);
  molt::ota::answer_confirm(true);
  EXPECT_TRUE(molt::ota::request_confirm("a", "1", 5) == molt::ota::ConfirmResult::TimedOut);
}

// Otherwise the first offer's "hide" takes the second offer's prompt away, and
// the second waits for an answer to something nobody can see.
HOST_TEST(confirm_takes_no_new_offer_until_the_old_prompt_is_gone) {
  g_seen.clear();
  molt::ota::set_confirm_prompt_handler(prompt_that_offers_again);
  EXPECT_TRUE(molt::ota::request_confirm("first", "1", 0) == molt::ota::ConfirmResult::TimedOut);
  EXPECT_TRUE(nested_result == molt::ota::ConfirmResult::Rejected);
  EXPECT_EQ(g_seen.size(), std::size_t{2});
  molt::ota::set_confirm_prompt_handler(nullptr);
}

// 0xffffffff ms is how a caller says "wait for as long as it takes".
HOST_TEST(confirm_waits_through_a_timeout_longer_than_the_tick_arithmetic) {
  molt::ota::set_confirm_prompt_handler(nullptr);
  std::atomic<bool> done{false};
  molt::ota::ConfirmResult result = molt::ota::ConfirmResult::TimedOut;
  std::thread waiting([&] {
    result = molt::ota::request_confirm("a", "1", 4294968u);  // * 1000 is 704 past 32 bits: 0 ticks
    done = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const bool gave_up = done;
  molt::ota::answer_confirm(true);
  waiting.join();
  EXPECT_TRUE(!gave_up);
  EXPECT_TRUE(result == molt::ota::ConfirmResult::Accepted);
}
