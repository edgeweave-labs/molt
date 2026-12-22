#include "fake_device.hpp"
#include "fake_http.hpp"
#include "test_support.hpp"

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
    ota::set_request_headers_hook(attach_token);
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::Armed);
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
    EXPECT_TRUE(ota::check_http_manifest("https://fw.example/m").ok);
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app") == ota::PullResult::Armed);
  });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
}

// A signed download URL is longer than the 512 bytes the client sends by default.
HOST_TEST(device_pull_follows_a_redirect_to_a_long_signed_url) {
  on_device([] {
    const std::string signed_url = "https://cdn.example/app.bin?sig=" + std::string(1500, 'a');
    fake::web({{"https://fw.example/app.bin", {302, signed_url, ""}},
               {signed_url, {200, "", text(fake::image("2.0.0"))}}});
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::Armed);
  });
}

HOST_TEST(device_pull_leaves_basic_credentials_behind_when_the_host_changes) {
  on_device([] {
    fake::web({{"https://fw.example/app.bin", {302, "https://cdn.example/app.bin", ""}},
               {"https://cdn.example/app.bin", {200, "", text(fake::image("2.0.0"))}}});
    ota::set_request_headers_hook([](esp_http_client_handle_t client) {
      esp_http_client_set_username(client, "device");
      esp_http_client_set_password(client, "secret");
      esp_http_client_set_authtype(client, HTTP_AUTH_TYPE_BASIC);
    });
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::Armed);
    EXPECT_EQ(fake::requests()[0].headers.count("Authorization"), std::size_t{1});
    EXPECT_EQ(fake::requests()[1].headers.count("Authorization"), std::size_t{0});
  });
}

HOST_TEST(device_pull_names_what_went_wrong) {
  on_device([] {
    static std::string message;
    ota::set_progress_handler([](const ota::Progress& progress) {
      if (progress.phase == ota::Phase::Failed) message = progress.message;
    });
    // Larger than the slot: the flash is fine, the image is not.
    fake::web({{"https://fw.example/app.bin", {200, "", text(fake::image("2.0.0", 0x50000))}}});
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::ImageRejected);
    EXPECT_EQ(message, "Image is too short, or too large for the update slot");
    // A good image whose boot record cannot be written: the other way round.
    fake::web({{"https://fw.example/app.bin", {200, "", text(fake::image("2.0.0"))}}});
    fake::break_flash_of("otadata");
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::WriteFailed);
    EXPECT_EQ(message, "Image was valid but could not be set as bootable");
  });
}

HOST_TEST(device_failed_background_pull_gives_everything_back) {
  on_device([] {
    fake::web({});
    const std::string url = "https://fw.example/" + std::string(100, 'a');
    EXPECT_TRUE(ota::start_pull(url));
    fake::web({});  // forgets the request, so that the count is Molt's
    const long before = fake::live_allocations();
    for (int i = 0; i < 5; ++i) EXPECT_TRUE(ota::start_pull(url));
    fake::web({});
    EXPECT_EQ(fake::live_allocations(), before);
  });
}

// A release that was rolled back is still the newest one on the server.
HOST_TEST(device_check_does_not_offer_the_release_this_device_rolled_back) {
  fake::new_device(0x40000, 0x40000);
  fake::flash("factory", fake::image("1.0.0"));
  const auto check = [](const char* url) {
    fake::web({{"https://fw.example/m.json", {200, "", kManifest}},
               {"https://fw.example/next.json",
                {200, "", R"({"version": "v2.0.1", "url": "https://fw.example/app.bin"})"}},
               {"https://fw.example/app.bin", {200, "", text(fake::image("2.0.0"))}}});
    return ota::check_http_manifest(url).update_available;
  };
  fake::boot([&] {
    EXPECT_TRUE(check("https://fw.example/m.json"));
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::Armed);
  });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");  // never confirmed
  EXPECT_EQ(fake::boot([&] {
    EXPECT_TRUE(!check("https://fw.example/m.json"));
    EXPECT_TRUE(check("https://fw.example/next.json"));
  }).version, "1.0.0");
}

HOST_TEST(device_manifest_may_carry_long_notes_and_says_when_it_is_too_large) {
  on_device([] {
    const auto manifest = [](std::size_t notes) {
      return R"({"version": "2.0.0", "url": "https://fw.example/app.bin", "notes": ")" +
             std::string(notes, 'n') + "\"}";
    };
    fake::web({{"https://fw.example/long.json", {200, "", manifest(2000)}},
               {"https://fw.example/huge.json", {200, "", manifest(20000)}}});
    EXPECT_TRUE(ota::check_http_manifest("https://fw.example/long.json").update_available);
    const ota::ReleaseInfo huge = ota::check_http_manifest("https://fw.example/huge.json");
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
    const ota::ReleaseInfo moved = ota::check_github_release("o/old", ".bin");
    EXPECT_TRUE(moved.update_available);
    EXPECT_EQ(moved.firmware_url, "https://github.com/o/n/app.bin");
    EXPECT_EQ(ota::check_github_release("o/big", ".bin").message, "GitHub's answer is too large");
  });
}

// Without a signature on the image, TLS is the only thing that says who made
// it. A redirect to http:// would hand that decision to anyone on the path.
HOST_TEST(device_pull_does_not_follow_a_redirect_out_of_https) {
  on_device([] {
    fake::web({{"https://fw.example/app.bin", {302, "http://cdn.example/app.bin", ""}},
               {"http://cdn.example/app.bin", {200, "", text(fake::image("6.6.6"))}}});
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") != ota::PullResult::Armed);
    EXPECT_EQ(fake::requests().size(), std::size_t{1});
  });
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

// The manifest names the image to install, so it needs the same protection.
HOST_TEST(device_manifest_is_only_read_over_https) {
  on_device([] {
    fake::web({{"http://fw.example/m.json", {200, "", kManifest}},
               {"https://fw.example/m.json", {200, "", kManifest}},
               {"https://fw.example/old.json", {301, "http://fw.example/m.json", ""}}});
    ota::set_request_headers_hook(attach_token);
    EXPECT_TRUE(!ota::check_http_manifest("http://fw.example/m.json").ok);
    EXPECT_TRUE(fake::requests().empty());
    EXPECT_TRUE(!ota::check_http_manifest("https://fw.example/old.json").ok);
    EXPECT_EQ(fake::requests().size(), std::size_t{1});
    EXPECT_TRUE(ota::check_http_manifest("https://fw.example/m.json").update_available);
  });
}

HOST_TEST(device_pull_refuses_a_download_that_was_cut_short) {
  on_device([] {
    const std::string whole = text(fake::image("2.0.0"));
    fake::Answer cut{200, "", whole.substr(0, 3000)};
    cut.announced_length = static_cast<long long>(whole.size());
    cut.cut_short = true;
    fake::web({{"https://fw.example/app.bin", cut}});
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::TransportFailed);
  });
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

// A release candidate that failed says nothing about the release, nor one build
// about the next.
HOST_TEST(device_is_offered_the_release_after_a_rejected_candidate) {
  const auto offered_after = [](const std::string& rejected, const std::string& released) {
    on_device([&] {
      fake::web({{"https://fw.example/app.bin", {200, "", text(fake::image(rejected))}}});
      EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") == ota::PullResult::Armed);
    });
    EXPECT_EQ(fake::boot([] {}).version, rejected);  // never confirmed
    // A boot is a process of its own; how it ends is what it can tell.
    return fake::boot([&] {
      EXPECT_EQ(ota::rejected_version(), rejected);
      fake::web({{"https://fw.example/m.json",
                  {200, "", R"({"version": ")" + released + R"(", "url": "https://fw.example/app.bin"})"}}});
      if (ota::check_http_manifest("https://fw.example/m.json").update_available) esp_restart();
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

// On a 32-bit device 4 GiB + 1 MiB would become 1 MiB.
HOST_TEST(device_pull_refuses_a_length_no_slot_can_hold) {
  on_device([] {
    fake::Answer huge{200, "", text(fake::image("2.0.0"))};
    huge.announced_length = 0x100000000LL + 4096;
    fake::web({{"https://fw.example/app.bin", huge}});
    EXPECT_TRUE(ota::pull_from_url("https://fw.example/app.bin") != ota::PullResult::Armed);
  });
}
