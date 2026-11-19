#include "molt/logring.h"

#include <cstring>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace {

struct Ring {
  std::vector<uint8_t> storage;
  molt_logring ring;
  explicit Ring(uint32_t cap = 1024, uint32_t epoch = 0x1234) : storage(cap) {
    if (molt_logring_init(&ring, storage.data(), cap, epoch) != 0) {
      throw std::runtime_error("init refused");
    }
  }
  void write(const std::string& s) { molt_logring_write(&ring, s.data(), s.size()); }
};

struct Got {
  std::vector<std::pair<uint32_t, std::string>> lines;
  molt_logread res;
};

Got read(Ring& r, int has_after, uint32_t after, uint32_t max_lines = 40,
         size_t text_cap = 2400, uint32_t epoch = 0) {
  std::vector<char> text(text_cap);
  std::vector<molt_logline> out(40);
  Got g;
  molt_logring_read(&r.ring, has_after, after, epoch, max_lines, text.data(),
                    text.size(), out.data(), static_cast<uint32_t>(out.size()),
                    &g.res);
  for (uint32_t i = 0; i < g.res.count; ++i) {
    g.lines.emplace_back(out[i].seq, std::string(text.data() + out[i].off, out[i].len));
  }
  return g;
}

}  // namespace

HOST_TEST(logring_refuses_a_buffer_too_small_for_several_lines) {
  uint8_t tiny[100];
  molt_logring ring;
  EXPECT_EQ(molt_logring_init(&ring, tiny, sizeof(tiny), 1), -1);
}

HOST_TEST(logring_numbers_lines_from_one_and_hides_the_unfinished_one) {
  Ring r;
  r.write("one\ntwo\nthr");
  Got g = read(r, 0, 0);
  EXPECT_EQ(g.lines.size(), static_cast<size_t>(2));
  EXPECT_EQ(g.lines[0].first, 1u);
  EXPECT_EQ(g.lines[1].second, std::string("two"));
  r.write("ee\n");
  EXPECT_EQ(read(r, 0, 0, 1).lines[0].second, std::string("three"));
}

HOST_TEST(logring_after_returns_only_newer_lines_and_next_does_not_move_when_idle) {
  Ring r;
  for (int i = 1; i <= 10; ++i) r.write("l" + std::to_string(i) + "\n");
  Got g = read(r, 1, 7);
  EXPECT_EQ(g.lines.size(), static_cast<size_t>(3));
  EXPECT_EQ(g.res.next, 10u);
  Got idle = read(r, 1, 10);
  EXPECT_EQ(idle.lines.size(), static_cast<size_t>(0));
  EXPECT_EQ(idle.res.next, 10u);
  EXPECT_EQ(idle.res.dropped, 0u);
}

HOST_TEST(logring_overflow_drops_whole_oldest_lines_and_reports_dropped) {
  Ring r(1024);
  for (int i = 1; i <= 100; ++i) {
    char line[64];
    snprintf(line, sizeof(line), "line %03d xxxxxxxxxxxxxxxxxxxx\n", i);
    r.write(line);
  }
  Got g = read(r, 1, 0, 40, 4096);
  EXPECT_TRUE(g.lines.size() > 0);
  const uint32_t first = g.lines[0].first;
  EXPECT_TRUE(first > 1u);
  EXPECT_EQ(g.res.dropped, first - 1u);
  for (const auto& l : g.lines) {
    char want[64];
    snprintf(want, sizeof(want), "line %03u xxxxxxxxxxxxxxxxxxxx", l.first);
    EXPECT_EQ(l.second, std::string(want));  // never cut in half
  }
  EXPECT_EQ(read(r, 0, 0, 1).lines[0].first, 100u);
}

HOST_TEST(logring_sequence_numbers_are_not_reused_after_overflow) {
  Ring r(1024);
  for (int i = 0; i < 500; ++i) r.write("n" + std::to_string(i) + "\n");
  Got g = read(r, 0, 0, 1);
  EXPECT_EQ(g.lines[0].first, 500u);
  EXPECT_EQ(g.lines[0].second, std::string("n499"));
}

HOST_TEST(logring_a_different_epoch_or_a_future_sequence_means_reboot) {
  Ring r(1024, 0xAAAA);
  r.write("a\nb\nc\n");
  EXPECT_TRUE(!read(r, 1, 1, 40, 2400, 0xAAAA).res.reset);
  Got rebooted = read(r, 1, 1, 40, 2400, 0xBBBB);
  EXPECT_TRUE(rebooted.res.reset);
  EXPECT_EQ(rebooted.lines[0].first, 1u);
  EXPECT_TRUE(!read(r, 1, 1, 40, 2400, 0).res.reset);  // 0: first ask, not checked
  EXPECT_TRUE(read(r, 1, 99).res.reset);
  EXPECT_EQ(read(r, 0, 0).res.epoch, 0xAAAAu);
}

HOST_TEST(logring_limits_set_more) {
  Ring r(4096);
  for (int i = 0; i < 30; ++i) r.write(std::string(99, 'x') + "\n");
  Got by_count = read(r, 1, 0, 4);
  EXPECT_EQ(by_count.lines.size(), static_cast<size_t>(4));
  EXPECT_TRUE(by_count.res.more);
  EXPECT_EQ(by_count.res.next, 4u);
  Got by_text = read(r, 1, 0, 40, 350);
  EXPECT_EQ(by_text.lines.size(), static_cast<size_t>(3));
  EXPECT_TRUE(by_text.res.more);
}

HOST_TEST(logring_cleans_text_before_storing_it) {
  Ring r;
  r.write("\x1b[0;32mI (1) tag: hi\x1b[0m\r\n");
  r.write("a\x07" "b\tc\n");
  r.write(std::string("\xe4\xb8\xad") + "z\n");   // one CJK character: three non-ASCII bytes
  r.write("\n\n\x1b[0m\n");
  r.write(std::string(500, 'y') + "\nshort\n");
  Got g = read(r, 0, 0);
  EXPECT_EQ(g.lines[0].second, std::string("I (1) tag: hi"));
  EXPECT_EQ(g.lines[1].second, std::string("ab\tc"));
  EXPECT_EQ(g.lines[2].second, std::string("???z"));
  EXPECT_EQ(g.lines[3].second.size(), static_cast<size_t>(MOLT_LOG_MAX_LINE));
  EXPECT_EQ(g.lines[4].second, std::string("short"));
  EXPECT_EQ(g.lines.size(), static_cast<size_t>(5));  // empty lines were not stored
}

HOST_TEST(logring_joins_pieces_across_writes) {
  Ring r;
  for (const char* piece : {"I (1) ", "tag: ", "msg", "\x1b", "[0m", "\n"}) r.write(piece);
  EXPECT_EQ(read(r, 0, 0).lines[0].second, std::string("I (1) tag: msg"));
}

namespace {
int g_locks = 0;
int g_unlocks = 0;
void count_lock(void*) { ++g_locks; }
void count_unlock(void*) { ++g_unlocks; }
}  // namespace

HOST_TEST(logring_takes_the_lock_around_write_and_read) {
  Ring r;
  g_locks = g_unlocks = 0;
  molt_logring_set_lock(&r.ring, count_lock, count_unlock, nullptr);
  r.write("a\n");
  (void)read(r, 0, 0);
  EXPECT_EQ(g_locks, 2);
  EXPECT_EQ(g_unlocks, 2);
}
