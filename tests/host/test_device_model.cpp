// Whole lives of a device, made up at random: updates pushed, abandoned, damaged
// or armed twice, images confirmed or not, given up on, sent back to factory,
// unreadable when they should start, and the power lost anywhere, between two
// flash operations as well as in the middle of one. A small model next to it says
// what may run after each reset. The directed tests in test_device_update.cpp hold
// the histories somebody thought of; this is for the others.
#include "fake_device.hpp"
#include "test_support.hpp"

#include <sys/mman.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <esp_ota_ops.h>
#include <esp_system.h>

#include "molt/ota.hpp"
#include "molt/ota_push.hpp"

namespace {

constexpr std::uint32_t kSlot = 0x10000;
constexpr std::size_t kImageBytes = 9000;
constexpr int kTrials = 3;  // as in README: starts an update gets without a verdict
constexpr int kLives = 600;

struct Table {
  const char* name;
  int slots;
  bool factory;          // there is a factory partition
  bool factory_flashed;  // ... with an image in it
};

enum class Do { Confirm, Push, Abandon, PushDamaged, BootFactory, GiveUp };
struct Step {
  Do what;
  std::string version;
};

// What the application got done, for the model: a boot is a process of its own.
struct Notes {
  bool looked;
  bool pending;
  bool went_back;
  bool rejected;
  char last_version[40];
  int begun;     // steps started
  int finished;  // steps that returned
  esp_err_t result[8];
};

Notes& notes() {
  static Notes* shared = static_cast<Notes*>(
      mmap(nullptr, sizeof(Notes), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  return *shared;
}

esp_err_t feed(const std::vector<std::uint8_t>& bytes, std::size_t length) {
  molt::ota::PushUpdate update;
  esp_err_t result = update.begin(bytes.size());
  for (std::size_t at = 0; result == ESP_OK && at < length; at += 3000) {
    result = update.write(bytes.data() + at, std::min<std::size_t>(3000, length - at));
  }
  if (result != ESP_OK || length < bytes.size()) return result;
  return update.finish();
}

esp_err_t take(const Step& step) {
  switch (step.what) {
    case Do::Confirm: return molt::ota::PushUpdate::confirm();
    case Do::Push: return feed(fake::image(step.version, kImageBytes), kImageBytes);
    case Do::Abandon: return feed(fake::image(step.version, kImageBytes), 6000);
    case Do::PushDamaged: {
      std::vector<std::uint8_t> damaged = fake::image(step.version, kImageBytes);
      damaged[5000] ^= 1;
      return feed(damaged, kImageBytes);
    }
    case Do::BootFactory: return molt::ota::boot_factory();
    case Do::GiveUp:  // as the guard in README: only what is on trial
      if (molt::ota::PushUpdate::status().pending) molt::ota::rollback_and_reboot();
      return ESP_OK;
  }
  return ESP_FAIL;
}

void application(const std::vector<Step>& steps) {
  Notes& note = notes();
  const molt::ota::PushUpdate::Status status = molt::ota::PushUpdate::status();
  note.pending = status.pending;
  note.went_back = status.last_update.went_back;
  note.rejected = status.last_update.rejected;
  std::snprintf(note.last_version, sizeof(note.last_version), "%s", status.last_update.version.c_str());
  note.looked = true;
  for (std::size_t i = 0; i < steps.size(); ++i) {
    ++note.begun;
    note.result[i] = take(steps[i]);
    ++note.finished;
  }
}

class Life {
 public:
  Life(const Table& table, unsigned seed) : table_(table), random_(seed) {
    std::vector<fake::Slot> layout = {
        {"otadata", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0x2000}};
    if (table.factory) {
      layout.push_back({"factory", ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, kSlot});
    }
    static const char* const kLabels[] = {"ota_0", "ota_1", "ota_2"};
    for (int i = 0; i < table.slots; ++i) {
      layout.push_back({kLabels[i], ESP_PARTITION_TYPE_APP,
                        static_cast<esp_partition_subtype_t>(ESP_PARTITION_SUBTYPE_APP_OTA_0 + i), kSlot});
    }
    fake::new_device(layout);
    fake::flash(table.factory_flashed ? "factory" : "ota_0", fake::image("first", kImageBytes));
    home_ = {"first"};
    power_fails_ = chance(65);
    nvs_fails_ = chance(20);
  }

  // Empty, or what went wrong and how it came to that.
  std::string live(int boots) {
    for (int i = 0; i < boots && wrong_.empty(); ++i) {
      if (armed_for_sure_ && chance(8)) lose_the_armed_image();
      one_boot(plan(), power_fails_ && chance(50) ? pick(1, 150) : 0);
    }
    // Whatever happened, the device can be updated and keeps what is confirmed.
    if (wrong_.empty()) one_boot({}, 0);
    if (wrong_.empty() && trial_) one_boot({}, 0);
    if (wrong_.empty() && asks_again_) one_boot({{Do::Confirm, ""}}, 0);
    if (wrong_.empty()) one_boot({{Do::Push, "last"}}, 0);
    if (wrong_.empty()) one_boot({{Do::Confirm, ""}}, 0);
    if (wrong_.empty() && running_ != "last") wrong_ = "the last update did not start";
    if (wrong_.empty()) one_boot({}, 0);
    return wrong_.empty() ? "" : wrong_ + " after:" + history_;
  }
  const std::string& wrong() const { return wrong_; }

 private:
  int pick(int low, int high) { return std::uniform_int_distribution<int>(low, high)(random_); }
  bool chance(int percent) { return pick(1, 100) <= percent; }

  std::string next_version() {
    // Sometimes the one that failed before, as a server that still offers it.
    const bool idle = !last_failed_.empty() && armed_.count(last_failed_) == 0 && home_.count(last_failed_) == 0;
    if (idle && chance(40)) return last_failed_;
    return "v" + std::to_string(++versions_);
  }

  std::vector<Step> plan() {
    std::vector<Step> steps;
    if (chance(45)) steps.push_back({Do::Confirm, ""});
    for (int pushes = pick(0, 3); pushes > 0; --pushes) {
      steps.push_back({chance(70) ? Do::Push : chance(50) ? Do::Abandon : Do::PushDamaged, next_version()});
    }
    if (table_.factory_flashed && chance(12)) steps.push_back({Do::BootFactory, ""});
    if (steps.empty() && chance(40)) steps.push_back({Do::GiveUp, ""});
    return steps;
  }

  void fail(const std::string& what) {
    if (wrong_.empty()) wrong_ = what;
  }

  // The flash loses the image it is about to start.
  void lose_the_armed_image() {
    unreadable_ = *armed_.begin();
    const bool wiped = chance(50);
    if (wiped) exact_ = false;  // nothing is left to say which image it was
    for (const char* label : {"ota_0", "ota_1", "ota_2"}) {
      if (label[4] - '0' >= table_.slots || fake::version_in(label) != unreadable_) continue;
      if (wiped) fake::flash(label, {0xE9, 0, 0, 0});
      else fake::damage(label);
    }
    history_ += " {" + unreadable_ + " unreadable}";
  }

  void one_boot(const std::vector<Step>& steps, int cut) {
    const bool without_nvs = nvs_fails_ && chance(30);
    if (without_nvs) exact_ = false;
    fake::start_without_nvs(without_nvs);
    notes() = Notes{};
    const fake::Boot boot = fake::boot([&] { application(steps); }, cut);
    const Notes note = notes();
    const bool lost_power = boot.end == fake::End::PowerLost;
    fake::start_without_nvs(false);
    if (lost_power) ever_cut_ = true;
    if (lost_power) exact_ = false;
    history_ += "\n    " + (boot.version.empty() ? "(bootloader)" : boot.slot + "=" + boot.version);
    if (boot.end == fake::End::NoBootableImage) return fail("nothing left to start");
    if (boot.version.empty()) {
      // The bootloader was about to start it: that is one of its starts, and when
      // the boot record is lost the update is undone.
      for (const std::string& version : armed_) ++starts_[version];
      armed_for_sure_ = false;  // it may have lost the record it was rewriting
      return;
    }
    started(boot.version);
    if (note.looked) look(note);
    for (std::size_t i = 0; i < steps.size() && static_cast<int>(i) < note.begun; ++i) {
      apply(steps[i], static_cast<int>(i) < note.finished, note.result[i]);
    }
    if (lost_power) history_ += " [power lost at " + std::to_string(cut) + "]";
  }

  void started(const std::string& version) {
    if (trial_ && version != running_) trial_failed(running_);
    running_ = version;
    trial_ = false;
    if (!unreadable_.empty()) {
      // Which image ESP-IDF falls back to is up to the order of the slots. It is
      // an extra way back until something is confirmed.
      ++starts_[unreadable_];
      last_failed_ = unreadable_;
      trial_failed(unreadable_);
      unreadable_.clear();
      home_.insert(version);
    } else if (armed_.count(version) != 0) {
      trial_ = true;
      ++starts_[version];
      last_failed_ = version;
    } else if (home_.count(version) == 0) {
      fail(version + " runs, which was " + (starts_[version] > 0 ? "tried before and not confirmed" : "never armed"));
    } else if (armed_for_sure_) {
      fail("the update that was armed did not start");
    }
    armed_.clear();
    armed_for_sure_ = false;
  }

  void look(const Notes& note) {
    if (trial_ && !note.pending) fail(running_ + " is unconfirmed and does not say so");
    if (!trial_ && note.pending && !ever_cut_) fail(running_ + " is confirmed and does not say so");
    asks_again_ = !trial_ && note.pending;
    // What must hold whatever the power and NVS did.
    const std::string last = note.last_version;
    if (note.went_back == last.empty() || (note.rejected && !note.went_back)) fail("a confused status");
    if (note.went_back && starts_[last] == 0) fail(last + " counts as tried and never ran");
    if (note.rejected && given_up_.count(last) == 0 && starts_[last] < kTrials) {
      fail(last + " counts as rejected, without a verdict and with starts left");
    }
    // And what must be said when nothing got in the way.
    if (!exact_) return;
    if (note.went_back != (!story_.armed && !story_.version.empty())) fail("went back, or not, and says otherwise");
    if (note.went_back && last != story_.version) fail(last + " is not the last update");
    if (note.rejected != (note.went_back && (story_.given_up || story_.failures >= kTrials))) {
      fail(story_.version + " is rejected, or not, and the device says otherwise");
    }
  }

  // The last update: what the device should remember of it.
  struct Story {
    std::string version;
    bool armed = false;
    bool given_up = false;
    int failures = 0;
  };
  void trial_failed(const std::string& version) {
    if (story_.version != version || !story_.armed) return;
    story_.armed = false;
    ++story_.failures;
  }
  void replaced() {
    if (!story_.armed) return;
    story_.armed = false;
    if (story_.failures == 0 && !story_.given_up) story_ = Story{};
  }
  void armed(const std::string& version) {
    if (story_.version != version) story_ = Story{version};
    story_.armed = true;
  }

  void apply(const Step& step, bool finished, esp_err_t result) {
    static const char* const kNames[] = {"confirm", "push", "abandon", "damaged", "factory", "give up"};
    history_ += std::string(" ") + kNames[static_cast<int>(step.what)] + (step.version.empty() ? "" : ":") + step.version;
    if (finished) history_ += "=" + std::to_string(result);
    switch (step.what) {
      case Do::Confirm:
        if (finished && result != ESP_OK) fail("confirming " + running_ + " failed");
        if (finished) asks_again_ = false;
        if (!trial_) return;
        if (finished) {
          home_ = {running_};
          trial_ = false;
          last_failed_.clear();
          story_ = Story{};
        } else {
          home_.insert(running_);
        }
        return;
      case Do::Push:
      case Do::Abandon:
      case Do::PushDamaged:
        if (trial_) {
          if (finished && result != ESP_ERR_OTA_ROLLBACK_INVALID_STATE) fail("an update over the way back");
          return;
        }
        // The power went while Molt gave the running image the record it lacked.
        if (asks_again_ && finished && result == ESP_ERR_OTA_ROLLBACK_INVALID_STATE) return;
        replaced();
        if (step.what == Do::Push && finished) {
          if (result != ESP_OK) fail("the update was refused");
          armed(step.version);
          armed_ = {step.version};
          armed_for_sure_ = true;
          return;
        }
        if (step.what == Do::PushDamaged && finished && result != ESP_ERR_OTA_VALIDATE_FAILED) {
          fail("a damaged image was not refused");
        }
        armed_for_sure_ = false;
        if (finished) armed_.clear();
        if (step.what == Do::Push) armed_.insert(step.version);
        return;
      case Do::BootFactory:
        if (finished && result == ESP_OK) {
          home_ = {"first"};
          replaced();
          armed_.clear();
          trial_ = false;
        } else if (!finished) {
          home_.insert("first");
        }
        armed_for_sure_ = false;
        return;
      case Do::GiveUp:
        if (!trial_) return;
        given_up_.insert(running_);
        story_.armed = false;
        story_.given_up = true;
        return;
    }
  }

  const Table table_;
  std::mt19937 random_;
  std::set<std::string> home_;   // images that may run with no update armed
  std::set<std::string> armed_;  // updates that may be armed
  bool armed_for_sure_ = false;
  std::string running_;
  bool trial_ = false;  // the running image is not confirmed
  bool asks_again_ = false;  // it was, and lost its record
  bool ever_cut_ = false;
  bool exact_ = true;  // every record was written
  Story story_;
  bool power_fails_ = false;
  bool nvs_fails_ = false;
  std::string unreadable_;
  std::string last_failed_;
  std::map<std::string, int> starts_;
  std::set<std::string> given_up_;
  int versions_ = 0;
  std::string history_;
  std::string wrong_;
};

void live_many_lives(const Table& table) {
  std::map<std::string, int> kinds;
  std::string first;
  int bad = 0;
  for (int seed = 1; seed <= kLives; ++seed) {
    Life life(table, static_cast<unsigned>(seed));
    const std::string wrong = life.live(8);
    if (wrong.empty()) continue;
    ++bad;
    if (std::getenv("MOLT_TEST_LOG") != nullptr) std::printf("%s seed %d: %s\n", table.name, seed, wrong.c_str());
    if (first.empty()) first = "seed " + std::to_string(seed) + ": " + wrong;
    std::string kind = life.wrong();
    if (kind[0] == 'v') kind.erase(0, kind.find(' ') + 1);  // the version
    ++kinds[kind];
  }
  if (bad > 0) {
    std::string all = std::to_string(bad) + " of " + std::to_string(kLives) + " lives";
    for (const auto& [kind, count] : kinds) all += "\n  " + std::to_string(count) + " x " + kind;
    throw std::runtime_error(all + "\n  " + first);
  }
}

}  // namespace

HOST_TEST(device_model_two_slots) { live_many_lives({"2", 2, false, false}); }
HOST_TEST(device_model_three_slots) { live_many_lives({"3", 3, false, false}); }
HOST_TEST(device_model_factory_and_two_slots) { live_many_lives({"f2", 2, true, true}); }
HOST_TEST(device_model_factory_and_three_slots) { live_many_lives({"f3", 3, true, true}); }
HOST_TEST(device_model_blank_factory_and_two_slots) { live_many_lives({"b2", 2, true, false}); }
