#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>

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

// ---- persistent ring: the state outlives the molt_logring object (a "reboot" is a new molt_logring on the same bytes)

namespace {

struct Store {
  std::vector<uint8_t> bytes;
  molt_logring_persist persist;
  explicit Store(uint32_t cap = 1024) : bytes(cap, 0xA5) { memset(&persist, 0xA5, sizeof(persist)); }
};

struct Boot {
  molt_logring ring;
  molt_logring_boot info;
  Boot(Store& s, uint32_t epoch) {
    if (molt_logring_open_persistent(&ring, s.bytes.data(), static_cast<uint32_t>(s.bytes.size()), epoch, &s.persist,
                                     &info) != 0) {
      throw std::runtime_error("open refused");
    }
  }
  void write(const std::string& s) { molt_logring_write(&ring, s.data(), s.size()); }
  std::vector<std::string> lines() {
    std::vector<char> text(4096);
    std::vector<molt_logline> out(40);
    molt_logread res;
    molt_logring_read(&ring, 0, 0, 0, 40, text.data(), text.size(), out.data(), 40, &res);
    std::vector<std::string> v;
    for (uint32_t i = 0; i < res.count; ++i) v.emplace_back(text.data() + out[i].off, out[i].len);
    return v;
  }
};

}  // namespace

HOST_TEST(persistent_ring_garbage_memory_starts_empty_as_boot_one) {
  Store s;  // 0xA5 everywhere: what power-on RTC memory might hold
  Boot b(s, 1);
  EXPECT_TRUE(!b.info.restored);
  EXPECT_EQ(b.info.boots, 1u);
  EXPECT_EQ(b.info.lines, 0u);
  EXPECT_EQ(b.lines().size(), static_cast<size_t>(0));
}

HOST_TEST(persistent_ring_keeps_the_previous_runs_lines_across_a_reboot) {
  Store s;
  {
    Boot a(s, 1);
    a.write("first run line 1\nfirst run line 2\n");
  }
  Boot b(s, 2);
  EXPECT_TRUE(b.info.restored);
  EXPECT_EQ(b.info.boots, 2u);
  EXPECT_EQ(b.info.lines, 2u);
  b.write("second run\n");
  std::vector<std::string> l = b.lines();
  EXPECT_EQ(l.size(), static_cast<size_t>(3));
  EXPECT_EQ(l[0], std::string("first run line 1"));
  EXPECT_EQ(l[2], std::string("second run"));
  Boot c(s, 3);
  EXPECT_EQ(c.info.boots, 3u);
  EXPECT_EQ(c.lines().size(), static_cast<size_t>(3));
}

HOST_TEST(persistent_ring_sequence_numbers_continue_and_a_reader_is_told_to_restart) {
  Store s;
  {
    Boot a(s, 0xAAAA);
    a.write("one\ntwo\nthree\n");
  }
  Boot b(s, 0xBBBB);
  b.write("four\n");
  std::vector<char> text(512);
  std::vector<molt_logline> out(40);
  molt_logread res;
  // a reader that had read up to seq 3 of the old epoch
  molt_logring_read(&b.ring, 1, 3, 0xAAAA, 40, text.data(), text.size(), out.data(), 40, &res);
  EXPECT_TRUE(res.reset);
  EXPECT_EQ(res.epoch, 0xBBBBu);
  EXPECT_EQ(res.count, 4u);
  EXPECT_EQ(out[0].seq, 1u);
  EXPECT_EQ(out[3].seq, 4u);
}

HOST_TEST(persistent_ring_closes_an_unfinished_last_line) {
  Store s;
  {
    Boot a(s, 1);
    a.write("complete\ncut off in the mid");
  }
  Boot b(s, 2);
  EXPECT_TRUE(b.info.restored);
  EXPECT_EQ(b.info.lines, 2u);
  EXPECT_EQ(b.lines()[1], std::string("cut off in the mid"));
}

HOST_TEST(persistent_ring_survives_wrap_around_and_still_reads_whole_lines) {
  Store s(1024);
  {
    Boot a(s, 1);
    for (int i = 1; i <= 100; ++i) a.write("line " + std::to_string(i) + " xxxxxxxxxxxxxxxxxxxx\n");
  }
  Boot b(s, 2);
  EXPECT_TRUE(b.info.restored);
  std::vector<std::string> l = b.lines();
  EXPECT_TRUE(l.size() > 5);
  EXPECT_EQ(l.back(), std::string("line 100 xxxxxxxxxxxxxxxxxxxx"));
  for (const std::string& x : l) EXPECT_TRUE(x.rfind("line ", 0) == 0);   // never cut in half
}

HOST_TEST(persistent_ring_rejects_a_bad_checksum_a_new_size_and_non_text_bytes) {
  {
    Store s;
    { Boot a(s, 1); a.write("keep me\n"); }
    s.persist.used += 1;                       // a header that was only half refreshed
    Boot b(s, 2);
    EXPECT_TRUE(!b.info.restored);
    EXPECT_EQ(b.info.boots, 1u);
  }
  {
    Store s(1024);
    { Boot a(s, 1); a.write("keep me\n"); }
    s.bytes.resize(2048);                      // firmware built with another ring size
    Boot b(s, 2);
    EXPECT_TRUE(!b.info.restored);
  }
  {
    Store s;
    { Boot a(s, 1); a.write("keep me\n"); }
    s.bytes[2] = 0x01;                         // a header that checks out over bytes that are not log text
    Boot b(s, 2);
    EXPECT_TRUE(!b.info.restored);
    EXPECT_EQ(b.lines().size(), static_cast<size_t>(0));
  }
}

HOST_TEST(persistent_ring_refuses_a_buffer_that_is_too_small) {
  Store s(100);
  molt_logring ring;
  EXPECT_EQ(molt_logring_open_persistent(&ring, s.bytes.data(), 100, 1, &s.persist, nullptr), -1);
}

HOST_TEST(persistent_ring_header_follows_every_write_so_a_reset_between_writes_loses_nothing) {
  Store s;
  Boot a(s, 1);
  a.write("alpha\n");
  // no clean shutdown here: reopen on the same bytes while `a` is still alive, as a reset would
  Boot b(s, 2);
  EXPECT_TRUE(b.info.restored);
  EXPECT_EQ(b.lines()[0], std::string("alpha"));
}

// A reset does not wait for the end of a write. What is in the ring when it
// comes must still be whole lines: the oldest gone, never written over in part.
HOST_TEST(persistent_ring_survives_a_reset_at_every_byte_of_a_write) {
  constexpr size_t kBytes = 1024;
  struct Shared {
    molt_logring_persist persist;
    uint8_t bytes[kBytes];
  };
  const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  auto* shared = static_cast<Shared*>(
      mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  auto* text = static_cast<char*>(
      mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  EXPECT_TRUE(shared != MAP_FAILED && text != MAP_FAILED);
  // Reading on into the second page ends the process: that is the reset.
  EXPECT_EQ(mprotect(text + page, page, PROT_NONE), 0);
  const std::string line = "new " + std::string(90, 'n') + "\n";
  for (size_t cut = 0; cut <= line.size(); ++cut) {
    std::memset(shared, 0xa5, sizeof(*shared));
    std::memcpy(text + page - cut, line.data(), cut);
    const pid_t child = fork();
    if (child == 0) {
      // Quietly, or the system keeps a core dump of every one of them.
      std::signal(SIGSEGV, [](int) { _exit(1); });
      std::signal(SIGBUS, [](int) { _exit(1); });
      molt_logring ring;
      molt_logring_open_persistent(&ring, shared->bytes, kBytes, 1, &shared->persist, nullptr);
      for (int i = 100; i < 140; ++i) {
        const std::string old = "old " + std::to_string(i) + " xxxxxxxxxxxxxxxxxxxx\n";
        molt_logring_write(&ring, old.data(), old.size());
      }
      molt_logring_write(&ring, text + page - cut, line.size());
      _exit(0);
    }
    int status = 0;
    EXPECT_EQ(waitpid(child, &status, 0), child);
    molt_logring ring;
    molt_logring_boot boot;
    EXPECT_EQ(molt_logring_open_persistent(&ring, shared->bytes, kBytes, 2, &shared->persist, &boot), 0);
    EXPECT_TRUE(boot.restored);
    std::vector<char> out(kBytes + 64);
    std::vector<molt_logline> lines(64);
    molt_logread res;
    molt_logring_read(&ring, 0, 0, 0, 64, out.data(), out.size(), lines.data(), 64, &res);
    EXPECT_TRUE(res.count > 5);
    for (uint32_t i = 0; i < res.count; ++i) {
      const std::string got(out.data() + lines[i].off, lines[i].len);
      const bool last = i + 1 == res.count;
      EXPECT_TRUE((got.rfind("old ", 0) == 0 && got.size() == 28) || (last && line.rfind(got, 0) == 0));
    }
  }
  munmap(shared, sizeof(Shared));
  munmap(text, 2 * page);
}
