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

RTC_NOINIT_ATTR molt::remote_log::PersistentStore<4096> g_persistent_log;

void on_progress(const molt::ota::Progress& progress) {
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
  molt::ota::set_progress_handler(on_progress);

  molt::ota::PrefixInspector inspector("molt_component_smoke");
  (void)inspector.ready();
  (void)inspector.verdict();

  const uint8_t byte = 0xE9;
  const molt::ota::ImageInfo info =
      molt::ota::inspect_image_prefix(&byte, sizeof(byte), "molt_component_smoke");
  (void)molt::ota::image_verdict_message(info.verdict);

  molt::ota::Session session(0);
  (void)session.written();

  bool readable = false;
  (void)molt::ota::pending_verify(readable);
  (void)molt::ota::last_update().went_back;
  (void)molt::ota::running_slot_name();
  (void)molt::ota::boot_factory();
  const molt::ota::SlotLayout layout = molt::ota::slot_layout();
  (void)layout.rollback_possible;

  molt::ota::set_request_headers_hook([](esp_http_client_handle_t client) {
    esp_http_client_set_header(client, "Authorization", "Bearer smoke");
  });
  const molt::ota::ReleaseInfo release = molt::ota::check_http_manifest("");
  (void)release.update_available;

  molt::ota::PushUpdate push;
  (void)push.begin(0);
  (void)push.write(&byte, sizeof(byte));
  (void)push.finish();
  push.abort();
  (void)push.active();
  (void)molt::ota::PushUpdate::status().pending;
  (void)molt::ota::PushUpdate::confirm();
  (void)molt::ota::PushUpdate::status().last_update.rejected;
  (void)molt::ota::update_error_message(ESP_FAIL, info.verdict);
  molt::ota::PushUpdate::report_boot();

  (void)molt::remote_log::install(8192);
  (void)molt::remote_log::install_persistent(g_persistent_log);
  (void)molt::remote_log::boot_count();
  (void)molt::reset_reason::name();
  molt_logline lines[4];
  molt_logread result;
  char text[256];
  (void)molt::remote_log::read(false, 0, 0, 4, text, sizeof(text), lines, 4, &result);

  (void)molt::ota::pull_result_message(molt::ota::PullResult::Armed);
  (void)molt::ota::confirm_pending();
  molt::ota::set_confirm_prompt_handler(
      [](bool, const std::string&, const std::string&) {});
  const molt::ota::ReleaseInfo from_github = molt::ota::check_github_release("", ".bin");
  (void)from_github.ok;
}
