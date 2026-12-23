#include "molt/ota_pull.hpp"

#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>
#include <memory>

#include "molt/ota_http.hpp"
#include "molt/ota_layout.hpp"
#include "molt/ota_session.hpp"

namespace molt::ota {
namespace {

constexpr char kTag[] = "ota";
// 4 KiB per read: one flash page's worth, and small enough to sit alongside
// the mbedTLS handshake on the calling task's stack budget.
constexpr std::size_t kChunkBytes = 4096;

void report_failure(const char* reason) {
  Progress progress;
  progress.phase = Phase::Failed;
  progress.message = reason;
  publish_progress(progress);
}

}  // namespace

PullResult pull_from_url(const std::string& url) {
  if (url.rfind("https://", 0) != 0) {
    // Plain HTTP would let anything on the path substitute the firmware. The
    // image validator would still reject a non-image, but it cannot tell a
    // genuine build from an attacker's genuine-looking one.
    ESP_LOGE(kTag, "refusing a non-HTTPS firmware URL");
    report_failure("Firmware URL must be https");
    return PullResult::InsecureUrl;
  }

  esp_http_client_config_t config = request_config(url.c_str());
  // Release builds of a firmware host commonly redirect to a CDN or to a
  // versioned object; without this the body would be the redirect page and
  // the validator would (correctly, but confusingly) call it not-firmware.
  config.disable_auto_redirect = false;

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (client == nullptr) {
    report_failure("Could not start the download");
    return PullResult::TransportFailed;
  }

  struct Closer {
    esp_http_client_handle_t client;
    ~Closer() {
      esp_http_client_close(client);
      esp_http_client_cleanup(client);
    }
  } closer{client};

  apply_request_headers(client);

  const int status = open_following_redirects(client, url);
  if (status == kInsecureRedirect) {
    report_failure(pull_result_message(PullResult::InsecureRedirect));
    return PullResult::InsecureRedirect;
  }
  if (status < 0) {
    report_failure("Could not reach the firmware host");
    return PullResult::TransportFailed;
  }
  if (status != 200) {
    ESP_LOGE(kTag, "firmware host answered HTTP %d", status);
    report_failure("Firmware host returned an error");
    return PullResult::TransportFailed;
  }
  const int64_t content_length = esp_http_client_get_content_length(client);

  // A chunked response reports -1. That is workable - Session simply shows
  // WORKING instead of a percentage - so it is not treated as a failure.
  if (!length_fits_device(content_length)) {
    report_failure(update_error_message(ESP_ERR_INVALID_SIZE, ImageVerdict::Ok));
    return PullResult::ImageRejected;
  }
  const std::size_t total =
      content_length > 0 ? static_cast<std::size_t>(content_length) : 0;
  ESP_LOGW(kTag, "pulling firmware, %s",
           total > 0 ? "size known" : "size unknown (chunked)");

  Session session(total);
  // Internal RAM, not the default allocator. esp_flash_write() (see
  // spi_flash/esp_flash_api.c) only writes a source buffer directly when it
  // is already in internal DRAM; otherwise it copies through a 32-byte
  // on-stack bounce buffer (`uint32_t temp_buf[8]`), turning one 4 KiB write
  // into 128 tiny ones. On a project that mallocs from PSRAM by default this
  // buffer would otherwise land there and pay that on every chunk of the
  // whole download. Do not "simplify" this back to make_unique.
  struct HeapCapsDeleter {
    void operator()(uint8_t* p) const { heap_caps_free(p); }
  };
  std::unique_ptr<uint8_t[], HeapCapsDeleter> buffer(static_cast<uint8_t*>(
      heap_caps_malloc(kChunkBytes, MALLOC_CAP_INTERNAL)));
  if (buffer == nullptr) {
    report_failure("Could not allocate the download buffer");
    return PullResult::TransportFailed;
  }
  for (;;) {
    const int read = esp_http_client_read(
        client, reinterpret_cast<char*>(buffer.get()), kChunkBytes);
    if (read < 0) {
      ESP_LOGE(kTag, "firmware download broke off after %u bytes",
               static_cast<unsigned>(session.written()));
      report_failure("Download interrupted");
      return PullResult::TransportFailed;
    }
    if (read == 0) {
      // esp_http_client_read returns 0 at end of body, and also on a closed
      // connection mid-transfer. is_complete_data_received distinguishes the
      // two; without it a truncated download would be finalised as if whole
      // and only caught later by the image's own hash - if at all.
      if (!esp_http_client_is_complete_data_received(client)) {
        ESP_LOGE(kTag, "firmware download truncated at %u bytes",
                 static_cast<unsigned>(session.written()));
        report_failure("Download truncated");
        return PullResult::TransportFailed;
      }
      break;
    }
    const esp_err_t written =
        session.write(buffer.get(), static_cast<std::size_t>(read));
    if (written == ESP_OK) continue;
    const char* reason = update_error_message(written, session.verdict());
    ESP_LOGE(kTag, "firmware pull stopped: %s", reason);
    // Not over the head of the update that is in the way.
    if (written == ESP_ERR_INVALID_STATE) return PullResult::Busy;
    report_failure(reason);
    if (written == ESP_ERR_INVALID_VERSION || written == ESP_ERR_INVALID_SIZE) {
      return PullResult::ImageRejected;
    }
    if (written == ESP_ERR_OTA_ROLLBACK_INVALID_STATE) {
      // esp_ota_begin refuses a new slot while the running image is still
      // ESP_OTA_IMG_PENDING_VERIFY (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE).
      // That is not a flash write failure -- the flash is fine -- so it gets
      // its own PullResult rather than being folded into WriteFailed, which
      // would tell whoever installs twice in a row that the flash is broken
      // when what is actually true is "wait for the verification window".
      return PullResult::RollbackPending;
    }
    return PullResult::WriteFailed;
  }

  const esp_err_t finished = session.finish();
  if (finished != ESP_OK) {
    ESP_LOGE(kTag, "downloaded image failed finalisation: %s",
             esp_err_to_name(finished));
    // Session::finish() can fail for reasons that have nothing to do with
    // the image's own integrity: esp_ota_set_boot_partition() (called after
    // esp_ota_end() already accepted the image) fails for otadata reasons,
    // and under CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK it erases the slot and
    // answers ESP_ERR_OTA_SMALL_SEC_VER when the image's secure_version is
    // lower than what is stored in efuse (see app_update/esp_ota_ops.c).
    // Naming what actually happened matters here: a serial console may be
    // the only diagnostic surface a consumer has.
    const bool bad_image = finished == ESP_ERR_OTA_VALIDATE_FAILED ||
                           finished == ESP_ERR_OTA_SMALL_SEC_VER ||
                           finished == ESP_ERR_INVALID_SIZE;
    report_failure(bad_image ? update_error_message(finished, session.verdict())
                             : "Image was valid but could not be set as bootable");
    return bad_image ? PullResult::ImageRejected : PullResult::WriteFailed;
  }
  return PullResult::Armed;
}

const char* pull_result_message(PullResult result) {
  switch (result) {
    case PullResult::Armed:
      return "Firmware armed; restart to verify";
    case PullResult::InsecureUrl:
      return "Firmware URL must be https";
    case PullResult::InsecureRedirect:
      return "Firmware host redirects to an address that is not https";
    case PullResult::TransportFailed:
      return "Could not download the firmware";
    case PullResult::ImageRejected:
      return "Downloaded file is not valid firmware";
    case PullResult::WriteFailed:
      return "Could not write the firmware to flash";
    case PullResult::RollbackPending:
      return "Update blocked: running firmware not yet confirmed";
    case PullResult::Busy:
      return "Another update is in progress";
  }
  return "Update failed";
}

namespace {

// Genuinely writes flash (pull_from_url() feeds molt::ota::Session, which calls
// esp_ota_write()), so this task's stack must stay in internal RAM: a task
// whose stack lives in PSRAM must never run while the flash cache is
// disabled, which is exactly the window a flash write opens (see
// freertos/Kconfig's FREERTOS_TASK_CREATE_ALLOW_EXT_MEM help text). Nothing
// here moves to PSRAM.
//
// One at a time, refused rather than allowed to race: without this, two
// callers reaching start_pull at the same moment could each start a
// pull_task, and two molt::ota::Session instances would then call
// esp_ota_begin()/esp_ota_write() against the same partition concurrently.
// On the origin board (ESP32-S3-RLCD-4.2) the two callers that made this a
// real rather than theoretical risk were a settings-row install action and
// a network push arriving at the same moment - a genuine latent defect,
// found while this module was being changed for an unrelated reason, not
// something that case had ever been exercised against before. Refuse
// cleanly and immediately rather than block the caller until a slot frees
// up, since the caller may be one that cannot afford to block at all (see
// start_pull's own doc).
//
// A plain static atomic, not a lazily-created semaphore: two first-ever
// callers racing to create the semaphore could each see the handle null,
// each create their own, and each proceed as if they held the only one --
// the exact race this guard exists to close. compare_exchange_strong claims
// the slot atomically with no allocation and nothing to initialise lazily.
std::atomic<bool> g_pull_busy{false};

bool claim_pull_slot() {
  bool expected = false;
  return g_pull_busy.compare_exchange_strong(expected, true);
}

// Releases the slot claimed by claim_pull_slot. Called on every exit from
// pull_task that is not esp_restart() (which does not return), and on
// start_pull's own failure path when the task never got created at all.
void release_pull_slot() { g_pull_busy.store(false); }

void pull_task(void* argument) {
  PullResult result;
  {
    // Owns the copy the caller handed over, so the URL cannot go out of scope
    // while the download is still running. In a block of its own because
    // vTaskDelete, below, does not return and so destroys nothing.
    const std::unique_ptr<std::string> url(static_cast<std::string*>(argument));
    result = pull_from_url(*url);
  }
  if (result == PullResult::Armed) {
    ESP_LOGW(kTag, "pulled firmware armed; restarting");
    esp_restart();  // Does not return; nothing left to release.
  }
  // pull_from_url already reported the reason through the progress handler.
  // Nothing to reboot for; the running image is untouched.
  ESP_LOGE(kTag, "firmware pull failed: %s", pull_result_message(result));
  release_pull_slot();
  vTaskDelete(nullptr);
}

}  // namespace

bool start_pull(const std::string& url) {
  if (!Session::available()) {
    ESP_LOGW(kTag, "firmware pull refused: another update is in progress");
    return false;
  }
  if (!claim_pull_slot()) {
    ESP_LOGW(kTag, "firmware pull refused: a pull is already in progress");
    return false;
  }
  auto owned = std::make_unique<std::string>(url);
  // 16384 B: 4096 would not survive the TLS handshake alone, and this
  // additionally holds a 4 KiB read buffer. Internal RAM - see pull_task's
  // own comment for why this stack cannot move to PSRAM.
  if (xTaskCreate(&pull_task, "ota_pull", 16384, owned.get(),
                  tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
    ESP_LOGE(kTag,
             "firmware pull task creation failed: free internal=%u largest "
             "block=%u",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(
                 heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    release_pull_slot();
    return false;
  }
  // The task owns it now.
  (void)owned.release();
  return true;
}

}  // namespace molt::ota
