#include "fake_device.hpp"
#include "fake_http.hpp"
#include "test_support.hpp"

#include <cstdint>
#include <functional>

#include <esp_http_client.h>
#include <esp_system.h>

#include "molt/ota.hpp"
#include "molt/ota_http.hpp"
#include "molt/ota_progress.hpp"
#include "molt/ota_pull.hpp"
#include "molt/ota_push.hpp"
#include "molt/ota_source.hpp"

namespace {

std::string text(const std::vector<std::uint8_t>& bytes) { return {bytes.begin(), bytes.end()}; }

void on_device(const std::function<void()>& app) {
  fake::new_device(0x40000, 0x40000);
  fake::flash("factory", fake::image("1.0.0"));
  fake::boot(app);
}

void attach_token(esp_http_client_handle_t client) {
  esp_http_client_set_header(client, "Authorization", "Bearer secret");
}

const char kManifest[] = R"({"version": "2.0.0", "url": "https://fw.example/app.bin"})";

}  // namespace

HOST_TEST(device_pull_installs_what_the_url_serves) {
  on_device([] {
    fake::web({{"https://fw.example/app.bin", {302, "https://cdn.example/app.bin", ""}},
               {"https://cdn.example/app.bin", {200, "", text(fake::image("2.0.0"))}}});
    molt::ota::set_request_headers_hook(attach_token);
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") == molt::ota::PullResult::Armed);
    EXPECT_EQ(fake::requests().size(), std::size_t{2});
    EXPECT_EQ(fake::requests()[0].headers.count("Authorization"), std::size_t{1});
    EXPECT_EQ(fake::requests()[1].headers.count("Authorization"), std::size_t{0});
  });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
}

// "Moved, see <a href=...>" arrives together with the headers and stays in the
// client's buffer when the next request goes to the same host.
HOST_TEST(device_pull_does_not_take_the_redirect_page_for_the_firmware) {
  on_device([] {
    fake::web({{"https://fw.example/app", {301, "https://fw.example/app.bin", "<html>Moved</html>"}},
               {"https://fw.example/app.bin", {200, "", text(fake::image("2.0.0"))}},
               {"https://fw.example/m", {301, "HTTPS://fw.example/m.json", "<html>Moved</html>"}},
               {"HTTPS://fw.example/m.json", {200, "", kManifest}}});
    EXPECT_TRUE(molt::ota::check_http_manifest("https://fw.example/m").ok);
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app") == molt::ota::PullResult::Armed);
  });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
}

// A signed download URL is longer than the 512 bytes the client sends by default.
HOST_TEST(device_pull_follows_a_redirect_to_a_long_signed_url) {
  on_device([] {
    const std::string signed_url = "https://cdn.example/app.bin?sig=" + std::string(1500, 'a');
    fake::web({{"https://fw.example/app.bin", {302, signed_url, ""}},
               {signed_url, {200, "", text(fake::image("2.0.0"))}}});
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") == molt::ota::PullResult::Armed);
  });
}

HOST_TEST(device_pull_leaves_basic_credentials_behind_when_the_host_changes) {
  on_device([] {
    fake::web({{"https://fw.example/app.bin", {302, "https://cdn.example/app.bin", ""}},
               {"https://cdn.example/app.bin", {200, "", text(fake::image("2.0.0"))}}});
    molt::ota::set_request_headers_hook([](esp_http_client_handle_t client) {
      esp_http_client_set_username(client, "device");
      esp_http_client_set_password(client, "secret");
      esp_http_client_set_authtype(client, HTTP_AUTH_TYPE_BASIC);
    });
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") == molt::ota::PullResult::Armed);
    EXPECT_EQ(fake::requests()[0].headers.count("Authorization"), std::size_t{1});
    EXPECT_EQ(fake::requests()[1].headers.count("Authorization"), std::size_t{0});
  });
}

HOST_TEST(device_pull_names_what_went_wrong) {
  on_device([] {
    static std::string message;
    molt::ota::set_progress_handler([](const molt::ota::Progress& progress) {
      if (progress.phase == molt::ota::Phase::Failed) message = progress.message;
    });
    // Larger than the slot: the flash is fine, the image is not.
    fake::web({{"https://fw.example/app.bin", {200, "", text(fake::image("2.0.0", 0x50000))}}});
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") == molt::ota::PullResult::ImageRejected);
    EXPECT_EQ(message, "Image is too short, or too large for the update slot");
    // A good image whose boot record cannot be written: the other way round.
    fake::web({{"https://fw.example/app.bin", {200, "", text(fake::image("2.0.0"))}}});
    fake::break_flash_of("otadata");
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") == molt::ota::PullResult::WriteFailed);
    EXPECT_EQ(message, "Image was valid but could not be set as bootable");
  });
}

HOST_TEST(device_failed_background_pull_gives_everything_back) {
  on_device([] {
    fake::web({});
    const std::string url = "https://fw.example/" + std::string(100, 'a');
    EXPECT_TRUE(molt::ota::start_pull(url));
    fake::web({});  // forgets the request, so that the count is Molt's
    const long before = fake::live_allocations();
    for (int i = 0; i < 5; ++i) EXPECT_TRUE(molt::ota::start_pull(url));
    fake::web({});
    EXPECT_EQ(fake::live_allocations(), before);
  });
}

// Update checks against a server whose release does not work. Each boot is one
// round of an unattended device: check, install, restart.
namespace {

std::string manifest(const std::string& version) {
  return R"({"version": ")" + version + R"(", "url": "https://fw.example/app.bin"})";
}

bool offered(const std::string& release) {
  fake::web({{"https://fw.example/m.json", {200, "", manifest(release)}}});
  const molt::ota::ReleaseInfo info = molt::ota::check_http_manifest("https://fw.example/m.json");
  EXPECT_TRUE(info.ok);
  // Both checks have to say the same.
  fake::web({{"https://api.github.com/repos/o/n/releases/latest",
              {200, "", R"({"tag_name": ")" + release + R"(", "assets": [{"name": "app.bin",)"
                        R"( "browser_download_url": "https://github.com/o/n/app.bin"}]})"}}});
  const molt::ota::ReleaseInfo github = molt::ota::check_github_release("o/n", ".bin");
  EXPECT_TRUE(github.ok);
  EXPECT_EQ(github.update_available, info.update_available);
  return info.update_available;
}

molt::ota::PullResult pull(const std::vector<std::uint8_t>& image, std::size_t arrives = SIZE_MAX) {
  fake::Answer answer{200, "", text(image).substr(0, arrives)};
  answer.announced_length = static_cast<long long>(image.size());
  answer.cut_short = arrives < image.size();
  fake::web({{"https://fw.example/app.bin", answer}});
  return molt::ota::pull_from_url("https://fw.example/app.bin");
}

// What the guard in README does at the end of the trial.
void guard(bool renders, bool has_network) {
  bool readable = false;
  if (!molt::ota::pending_verify(readable)) return;
  switch (molt::ota::rollback_decision(readable, true, renders, has_network)) {
    case molt::ota::RollbackDecision::MarkValid: EXPECT_EQ(molt::ota::mark_valid(), ESP_OK); break;
    case molt::ota::RollbackDecision::Rollback:
      if (renders) esp_restart();
      molt::ota::rollback_and_reboot();
      break;
    case molt::ota::RollbackDecision::None: break;
  }
}

enum class Trial { Reset, GivesUp, NoNetwork, Blank };

// How often the image starts in `boots` rounds.
int starts(const std::string& release, const std::string& image_version, Trial trial, int boots = 12) {
  int count = 0;
  for (int i = 0; i < boots; ++i) {
    const fake::Boot boot = fake::boot([&] {
      if (molt::ota::PushUpdate::status().pending) {
        if (trial == Trial::GivesUp) molt::ota::rollback_and_reboot();
        if (trial == Trial::NoNetwork) guard(true, false);
        if (trial == Trial::Blank) guard(false, true);
        return;
      }
      if (!offered(release)) return;
      EXPECT_TRUE(pull(fake::image(image_version)) == molt::ota::PullResult::Armed);
      esp_restart();
    });
    if (boot.version == image_version) ++count;
  }
  return count;
}

void new_factory_device() {
  fake::new_device(0x40000, 0x40000);
  fake::flash("factory", fake::image("1.0.0"));
}

}  // namespace

HOST_TEST(device_does_not_install_a_release_again_that_gave_up_on_itself) {
  for (const char* image : {"2.0.0", "2.0", "v2.0.0-dirty", "2.0.0+b7", "v2.0.0-0-gabc1234"}) {
    new_factory_device();
    EXPECT_EQ(starts("v2.0.0", image, Trial::GivesUp), 1);
  }
  new_factory_device();
  EXPECT_EQ(starts("2.0.0+b7", "2.0.0", Trial::GivesUp), 1);
  fake::boot([] {
    EXPECT_EQ(molt::ota::last_update().version, "2.0.0");
    EXPECT_TRUE(molt::ota::PushUpdate::status().last_update.rejected);
    EXPECT_TRUE(!offered("2.0.0"));
    EXPECT_TRUE(offered("2.0.1"));
  });
}

// A reset does not say whose fault it was. Once may have been the power; an image
// that never gets as far as a verdict is not tried for ever.
HOST_TEST(device_tries_a_release_three_times_when_no_verdict_comes) {
  for (const char* image : {"2.0.0", "v2.0.0-dirty"}) {
    new_factory_device();
    EXPECT_EQ(starts("2.0.0", image, Trial::Reset), static_cast<int>(molt::ota::kUpdateTrials));
    fake::boot([] {
      EXPECT_TRUE(!offered("2.0.0"));
      EXPECT_TRUE(molt::ota::PushUpdate::status().last_update.rejected);
    });
  }
}

HOST_TEST(device_keeps_a_release_whose_first_trial_the_power_ended) {
  new_factory_device();
  EXPECT_EQ(starts("2.0.0", "2.0.0", Trial::Reset, 2), 1);
  fake::boot([] {
    EXPECT_TRUE(molt::ota::PushUpdate::status().last_update.went_back);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.rejected);
    EXPECT_TRUE(offered("2.0.0"));
    EXPECT_TRUE(pull(fake::image("2.0.0")) == molt::ota::PullResult::Armed);
  });
  fake::boot([] { EXPECT_EQ(molt::ota::mark_valid(), ESP_OK); });
  EXPECT_EQ(fake::boot([] {
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.went_back);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.rejected);
  }).version, "2.0.0");
}

// An access point that restarts at the wrong minute costs one of the three trials,
// not the release. An image that shows nothing has only itself to blame.
HOST_TEST(device_guard_does_not_condemn_a_release_for_a_missing_network) {
  new_factory_device();
  EXPECT_EQ(starts("2.0.0", "2.0.0", Trial::NoNetwork, 2), 1);
  fake::boot([] {
    EXPECT_TRUE(molt::ota::last_update().went_back);
    EXPECT_TRUE(offered("2.0.0"));
    EXPECT_TRUE(pull(fake::image("2.0.0")) == molt::ota::PullResult::Armed);
  });
  fake::boot([] { guard(true, true); });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");

  new_factory_device();
  EXPECT_EQ(starts("2.0.0", "2.0.0", Trial::NoNetwork), static_cast<int>(molt::ota::kUpdateTrials));
  new_factory_device();
  EXPECT_EQ(starts("2.0.0", "2.0.0", Trial::Blank), 1);
}

// The factory image has no boot record, so the one of the rejected image stays
// for as long as no other update is armed, whatever is in the slot by then.
HOST_TEST(device_offers_the_next_release_again_after_its_download_broke_off) {
  const auto broken_off = [] {
    EXPECT_TRUE(pull(fake::image("2.0.1", 20000), 9000) == molt::ota::PullResult::TransportFailed);
  };
  const auto damaged = [] {
    std::vector<std::uint8_t> image = fake::image("2.0.1", 20000);
    image[9000] ^= 1;
    EXPECT_TRUE(pull(image) == molt::ota::PullResult::ImageRejected);
  };
  const auto still_right = [] {
    fake::boot([] {
      EXPECT_TRUE(!offered("2.0.0"));
      EXPECT_TRUE(offered("2.0.1"));
      EXPECT_EQ(molt::ota::last_update().version, "2.0.0");
    });
  };
  for (const std::function<void()>& mishap : {std::function<void()>(broken_off), std::function<void()>(damaged)}) {
    new_factory_device();
    EXPECT_EQ(starts("2.0.0", "2.0.0", Trial::GivesUp), 1);
    fake::boot(mishap);
    still_right();
  }
  for (int cut = 1;; ++cut) {
    new_factory_device();
    EXPECT_EQ(starts("2.0.0", "2.0.0", Trial::GivesUp, 3), 1);
    if (fake::boot(broken_off, cut).end != fake::End::PowerLost) break;
    still_right();
  }
}

// What tells images apart is the build, not the name.
HOST_TEST(device_counts_the_trials_of_each_build_by_itself) {
  new_factory_device();
  for (int build = 0; build < 5; ++build) {
    EXPECT_EQ(fake::boot([&] {
      EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.rejected);
      EXPECT_TRUE(pull(fake::image("2.0.0", 4096, build)) == molt::ota::PullResult::Armed);
    }).version, "1.0.0");
    EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
  }
}

// Rather offered once too often than never again.
HOST_TEST(device_without_a_usable_nvs_withholds_nothing) {
  new_factory_device();
  fake::start_without_nvs(true);
  EXPECT_EQ(starts("2.0.0", "2.0.0", Trial::GivesUp, 6), 3);
  fake::start_without_nvs(false);
  // Nor does a record that could not be replaced speak for another image.
  new_factory_device();
  fake::boot([] { EXPECT_TRUE(pull(fake::image("2.0.0")) == molt::ota::PullResult::Armed); });
  fake::boot([] { fake::break_flash_of("nvs"); });
  for (int round = 0; round < 4; ++round) {
    fake::boot([] {
      fake::break_flash_of("nvs");
      EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.rejected);
      EXPECT_TRUE(pull(fake::image("2.0.1")) == molt::ota::PullResult::Armed);
    });
    EXPECT_EQ(fake::boot([] {}).version, "2.0.1");
  }
  fake::boot([] {
    EXPECT_TRUE(offered("2.0.0"));
    EXPECT_TRUE(offered("2.0.1"));
  });
}

HOST_TEST(device_manifest_may_carry_long_notes_and_says_when_it_is_too_large) {
  on_device([] {
    const auto with_notes = [](std::size_t notes) {
      return R"({"version": "2.0.0", "url": "https://fw.example/app.bin", "notes": ")" +
             std::string(notes, 'n') + "\"}";
    };
    fake::web({{"https://fw.example/long.json", {200, "", with_notes(2000)}},
               {"https://fw.example/huge.json", {200, "", with_notes(20000)}}});
    EXPECT_TRUE(molt::ota::check_http_manifest("https://fw.example/long.json").update_available);
    const molt::ota::ReleaseInfo huge = molt::ota::check_http_manifest("https://fw.example/huge.json");
    EXPECT_TRUE(!huge.ok);
    EXPECT_EQ(huge.message, "Firmware manifest is too large");
  });
}

HOST_TEST(device_github_check_follows_a_renamed_repository_and_names_a_huge_answer) {
  on_device([] {
    const std::string release =
        R"({"tag_name": "v2.0.0", "body": "x", "assets": [{"name": "app.bin",)"
        R"( "browser_download_url": "https://github.com/o/n/app.bin"}]})";
    fake::web({{"https://api.github.com/repos/o/old/releases/latest",
                {301, "https://api.github.com/repositories/1/releases/latest", "{\"message\": \"Moved\"}"}},
               {"https://api.github.com/repositories/1/releases/latest", {200, "", release}},
               {"https://api.github.com/repos/o/big/releases/latest",
                {200, "", "{\"body\": \"" + std::string(40000, 'x') + "\"}"}}});
    const molt::ota::ReleaseInfo moved = molt::ota::check_github_release("o/old", ".bin");
    EXPECT_TRUE(moved.update_available);
    EXPECT_EQ(moved.firmware_url, "https://github.com/o/n/app.bin");
    EXPECT_EQ(molt::ota::check_github_release("o/big", ".bin").message, "GitHub's answer is too large");
  });
}

// Without a signature on the image, TLS is the only thing that says who made
// it. A redirect to http:// would hand that decision to anyone on the path.
HOST_TEST(device_pull_does_not_follow_a_redirect_out_of_https) {
  on_device([] {
    fake::web({{"https://fw.example/app.bin", {302, "http://cdn.example/app.bin", ""}},
               {"http://cdn.example/app.bin", {200, "", text(fake::image("6.6.6"))}}});
    // The URL that was configured is fine; do not send anybody to look at it.
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") == molt::ota::PullResult::InsecureRedirect);
    EXPECT_EQ(fake::requests().size(), std::size_t{1});
    EXPECT_TRUE(molt::ota::pull_from_url("http://fw.example/app.bin") == molt::ota::PullResult::InsecureUrl);
  });
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

// The manifest names the image to install, so it needs the same protection.
HOST_TEST(device_manifest_is_only_read_over_https) {
  on_device([] {
    fake::web({{"http://fw.example/m.json", {200, "", kManifest}},
               {"https://fw.example/m.json", {200, "", kManifest}},
               {"https://fw.example/old.json", {301, "http://fw.example/m.json", ""}}});
    molt::ota::set_request_headers_hook(attach_token);
    EXPECT_EQ(molt::ota::check_http_manifest("http://fw.example/m.json").message, "Firmware manifest URL must be https");
    EXPECT_TRUE(fake::requests().empty());
    EXPECT_EQ(molt::ota::check_http_manifest("https://fw.example/old.json").message,
              "Firmware host redirects to an address that is not https");
    EXPECT_EQ(fake::requests().size(), std::size_t{1});
    EXPECT_TRUE(molt::ota::check_http_manifest("https://fw.example/m.json").update_available);
  });
}

HOST_TEST(device_pull_refuses_a_download_that_was_cut_short) {
  on_device([] {
    const std::string whole = text(fake::image("2.0.0"));
    fake::Answer cut{200, "", whole.substr(0, 3000)};
    cut.announced_length = static_cast<long long>(whole.size());
    cut.cut_short = true;
    fake::web({{"https://fw.example/app.bin", cut}});
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") == molt::ota::PullResult::TransportFailed);
  });
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

// A release candidate that failed says nothing about the release, nor one build
// about the next.
HOST_TEST(device_is_offered_the_release_after_a_rejected_candidate) {
  const auto offered_after = [](const std::string& rejected, const std::string& released) {
    new_factory_device();
    fake::boot([&] { EXPECT_TRUE(pull(fake::image(rejected)) == molt::ota::PullResult::Armed); });
    EXPECT_EQ(fake::boot([] { molt::ota::rollback_and_reboot(); }).version, rejected);
    // A boot is a process of its own; how it ends is what it can tell.
    return fake::boot([&] {
      EXPECT_TRUE(molt::ota::last_update().rejected);
      EXPECT_EQ(molt::ota::last_update().version, rejected);
      if (offered(released)) esp_restart();
    }).end == fake::End::Restarted;
  };
  EXPECT_TRUE(offered_after("2.0.0-rc1", "2.0.0"));
  EXPECT_TRUE(offered_after("1.2.3.1", "1.2.3.2"));
  EXPECT_TRUE(!offered_after("2.0.0", "v2.0.0"));
  EXPECT_TRUE(!offered_after("1.2.0", "1.2"));
  // The image has room for 31 characters of its version.
  const std::string long_version = "2.0.0-rc1+build.20251223.nightly.7";
  EXPECT_TRUE(!offered_after(long_version.substr(0, 31), "v" + long_version));
}

// "Up to date" would be a guess, and the update never comes.
HOST_TEST(device_says_that_its_own_version_cannot_be_compared) {
  fake::new_device(0x40000, 0x40000);
  fake::flash("factory", fake::image("0bdcc81-dirty"));
  fake::boot([] {
    fake::web({{"https://fw.example/m.json", {200, "", kManifest}},
               {"https://api.github.com/repos/o/n/releases/latest",
                {200, "", R"({"tag_name": "v2.0.0", "assets": [{"name": "app.bin",)"
                          R"( "browser_download_url": "https://github.com/o/n/app.bin"}]})"}}});
    for (const molt::ota::ReleaseInfo& info : {molt::ota::check_http_manifest("https://fw.example/m.json"),
                                         molt::ota::check_github_release("o/n", ".bin")}) {
      EXPECT_TRUE(info.ok);
      EXPECT_TRUE(!info.update_available);
      EXPECT_TRUE(info.message.find("no version number") != std::string::npos);
    }
  });
}

HOST_TEST(device_pull_says_when_another_update_is_in_the_way) {
  on_device([] {
    static int failures = 0;
    molt::ota::set_progress_handler([](const molt::ota::Progress& progress) {
      if (progress.phase == molt::ota::Phase::Failed) ++failures;
    });
    const std::vector<std::uint8_t> image = fake::image("3.0.0");
    molt::ota::PushUpdate pushed;
    EXPECT_EQ(pushed.begin(image.size()), ESP_OK);
    EXPECT_EQ(pushed.write(image.data(), 2000), ESP_OK);
    const molt::ota::PullResult result = pull(fake::image("2.0.0"));
    EXPECT_TRUE(result == molt::ota::PullResult::Busy);
    EXPECT_EQ(std::string(molt::ota::pull_result_message(result)), "Another update is in progress");
    EXPECT_EQ(failures, 0);
    EXPECT_EQ(pushed.write(image.data() + 2000, image.size() - 2000), ESP_OK);
    EXPECT_EQ(pushed.finish(), ESP_OK);
  });
  EXPECT_EQ(fake::boot([] {}).version, "3.0.0");
}

// The client takes a user name and password out of the URL. Moving on within the
// host is no reason to forget them; leaving it is.
HOST_TEST(device_keeps_credentials_from_the_url_within_the_host_only) {
  on_device([] {
    fake::web({{"https://fw.example/rel", {302, "https://fw.example/app.bin", ""}},
               {"https://fw.example/app.bin", {302, "https://cdn.example/app.bin", ""}},
               {"https://cdn.example/app.bin", {200, "", text(fake::image("2.0.0"))}}});
    molt::ota::set_request_headers_hook([](esp_http_client_handle_t client) {
      esp_http_client_set_authtype(client, HTTP_AUTH_TYPE_BASIC);
    });
    EXPECT_TRUE(molt::ota::pull_from_url("https://device:secret@fw.example/rel") == molt::ota::PullResult::Armed);
    EXPECT_EQ(fake::requests()[0].headers.count("Authorization"), std::size_t{1});
    EXPECT_EQ(fake::requests()[1].headers.count("Authorization"), std::size_t{1});
    EXPECT_EQ(fake::requests()[2].headers.count("Authorization"), std::size_t{0});
  });
}

// On a 32-bit device 4 GiB + 1 MiB would become 1 MiB.
HOST_TEST(device_pull_refuses_a_length_no_slot_can_hold) {
  on_device([] {
    fake::Answer huge{200, "", text(fake::image("2.0.0"))};
    huge.announced_length = 0x100000000LL + 4096;
    fake::web({{"https://fw.example/app.bin", huge}});
    EXPECT_TRUE(molt::ota::pull_from_url("https://fw.example/app.bin") != molt::ota::PullResult::Armed);
  });
}
