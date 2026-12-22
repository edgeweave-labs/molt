// Compile and link check for Molt's public headers. Not a test of behaviour:
// nothing here runs on hardware, and it deliberately touches every unit,
// including the ones a real consumer would leave unlinked.
#include <molt/ota_image.hpp>
#include <molt/ota_prefix.hpp>
#include <molt/ota_progress.hpp>
#include <molt/ota_session.hpp>
#include <molt/ota.hpp>
#include <molt/ota_layout.hpp>
#include <molt/ota_http.hpp>
#include <molt/ota_source.hpp>
#include <molt/ota_confirm.hpp>
#include <molt/ota_pull.hpp>
#include <molt/ota_push.hpp>
#include <molt/remote_log.hpp>
#include <molt/reset_reason.hpp>

#include <esp_attr.h>
#include <nvs_flash.h>

#include <cstdint>

namespace {

RTC_NOINIT_ATTR remote_log::PersistentStore<4096> g_persistent_log;

void on_progress(const ota::Progress& progress) {
  // Reading every field, so an accidental change to one is a compile error
  // here rather than a surprise in a consumer.
  (void)progress.phase;
  (void)progress.percent;
  (void)progress.version;
  (void)progress.message;
}

}  // namespace

extern "C" void app_main(void) {
  (void)nvs_flash_init();
  ota::set_progress_handler(on_progress);

  ota::PrefixInspector inspector("molt_component_smoke");
  (void)inspector.ready();
  (void)inspector.verdict();

  const uint8_t byte = 0xE9;
  const ota::ImageInfo info =
      ota::inspect_image_prefix(&byte, sizeof(byte), "molt_component_smoke");
  (void)ota::image_verdict_message(info.verdict);

  ota::Session session(0);
  (void)session.written();

  bool readable = false;
  (void)ota::pending_verify(readable);
  (void)ota::update_was_rejected();
  (void)ota::last_update().went_back;
  (void)ota::running_slot_name();
  (void)ota::boot_factory();
  const ota::SlotLayout layout = ota::slot_layout();
  (void)layout.rollback_possible;

  ota::set_request_headers_hook([](esp_http_client_handle_t client) {
    esp_http_client_set_header(client, "Authorization", "Bearer smoke");
  });
  const ota::ReleaseInfo release = ota::check_http_manifest("");
  (void)release.update_available;

  ota::PushUpdate push;
  (void)push.begin(0);
  (void)push.write(&byte, sizeof(byte));
  (void)push.finish();
  push.abort();
  (void)push.active();
  (void)ota::PushUpdate::status().pending;
  (void)ota::PushUpdate::confirm();
  (void)ota::rejected_version();
  (void)ota::update_error_message(ESP_FAIL, info.verdict);
  ota::PushUpdate::report_boot();

  (void)remote_log::install(8192);
  (void)remote_log::install_persistent(g_persistent_log);
  (void)remote_log::boot_count();
  (void)reset_reason::name();
  molt_logline lines[4];
  molt_logread result;
  char text[256];
  (void)remote_log::read(false, 0, 0, 4, text, sizeof(text), lines, 4, &result);

  (void)ota::pull_result_message(ota::PullResult::Armed);
  (void)ota::confirm_pending();
  ota::set_confirm_prompt_handler(
      [](bool, const std::string&, const std::string&) {});
  const ota::ReleaseInfo from_github = ota::check_github_release("", ".bin");
  (void)from_github.ok;
}
