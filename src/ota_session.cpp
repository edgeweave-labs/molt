#include "molt/ota_session.hpp"

#include <atomic>

#include "molt/ota.hpp"
#include "molt/ota_quiesce.hpp"

#include <esp_app_desc.h>
#include <esp_log.h>
#include <esp_partition.h>

namespace ota {
namespace {

constexpr char kTag[] = "ota";

// The one Session that may write, whichever feeder it belongs to. Two would
// erase and write the same slot under each other.
std::atomic<const Session*> g_writer{nullptr};

}  // namespace

const char* update_error_message(esp_err_t error, ImageVerdict verdict) {
  switch (error) {
    case ESP_ERR_INVALID_VERSION:
      return image_verdict_message(verdict);
    case ESP_ERR_INVALID_SIZE:
      return "Image is too short, or too large for the update slot";
    case ESP_ERR_OTA_ROLLBACK_INVALID_STATE:
      return "Running firmware not yet confirmed; cannot start an update";
    case ESP_ERR_INVALID_STATE:
      return "Another update is in progress";
    case ESP_ERR_NOT_FOUND:
    case ESP_ERR_OTA_PARTITION_CONFLICT:
      return "No free slot to install an update into";
    case ESP_ERR_OTA_VALIDATE_FAILED:
      return "Image failed its own integrity check";
    case ESP_ERR_OTA_SMALL_SEC_VER:
      return "Image rejected: security version is lower than the device "
             "already ran (anti-rollback)";
    default:
      return "Could not write to flash";
  }
}

// The expected project name is the running image's own: an image is for this
// device when it is a build of the same firmware. Nothing to configure, and
// no way for a configured value to be wrong. esp_app_get_description() cannot
// return null for a running image, but the fallback is spelled out anyway
// because "" would accept nothing rather than everything, which is the safe
// direction if that ever stops being true.
Session::Session(std::size_t total_bytes, uint16_t expected_chip_id)
    : prefix_(esp_app_get_description() != nullptr
                  ? esp_app_get_description()->project_name
                  : "",
              expected_chip_id),
      total_(total_bytes) {}

Session::~Session() { abort(); }

void Session::publish(Phase phase) {
  Progress progress;
  progress.phase = phase;
  if (total_ > 0) {
    const std::size_t percent = written_ * 100 / total_;
    progress.percent = static_cast<int>(percent > 100 ? 100 : percent);
  }
  // Only meaningful once the prefix has been judged; before that it is the
  // empty string the struct already defaults to. Valid for this call only —
  // see publish_progress's LIFETIME note.
  if (prefix_.ready()) progress.version = prefix_.info().version.c_str();
  publish_progress(progress);
}

bool Session::available() { return g_writer.load() == nullptr; }

namespace {

// ESP-IDF keeps two boot records, and arming an update overwrites the one that is
// not current. Normally that is an old image's. But when the current record is
// not the running image's, the one overwritten would be, and with it goes the
// only way back. That is so while an armed update waits for the restart, and
// after the bootloader could not load an update and came back here by itself.
// When that other image is the one about to be erased (`target`; with two slots
// it always is), take its record out first, which leaves the running image's
// alone and makes it current again. With more slots it can be a third one, and
// then the record overwritten is not the running image's either.
void drop_record_of_other_image(const esp_partition_t* target) {
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* next = esp_ota_get_boot_partition();
  if (next == nullptr || next == running || next != target) {
    return;  // the usual case, or boot_factory() has left no record at all
  }
  ESP_LOGW(kTag, "this update takes the place of the one in slot %s", next->label);
  if (running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
    // Factory has no record of its own, and boots when there is none. An older
    // image's goes too: the bootloader chose factory although it had that one.
    const esp_err_t cleared = esp_ota_set_boot_partition(running);
    if (cleared != ESP_OK) {
      ESP_LOGW(kTag, "cannot clear the boot records: %s", esp_err_to_name(cleared));
    }
    return;
  }
  const esp_err_t result = esp_ota_mark_app_invalid_rollback();
  // Not a reason to refuse the update: it fails when the running image has no
  // record that could be lost, and then an update is what puts things right.
  if (result != ESP_OK) {
    ESP_LOGW(kTag, "the running image has no boot record to go back to: %s",
             esp_err_to_name(result));
    return;
  }
  // That record now says "rejected", which is what the bootloader writes about an
  // image it gave up on. This one was only replaced. esp_ota_begin() removes it
  // too, but not without CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE, nor when the
  // slot cannot be erased.
  (void)esp_ota_invalidate_inactive_ota_data_slot();
}

}  // namespace

esp_err_t Session::open_slot() {
  const Session* nobody = nullptr;
  if (!g_writer.compare_exchange_strong(nobody, this)) {
    ESP_LOGE(kTag, "another update is being written");
    return ESP_ERR_INVALID_STATE;
  }
  const esp_err_t result = open_claimed_slot();
  if (result != ESP_OK) g_writer.store(nullptr);
  return result;
}

esp_err_t Session::open_claimed_slot() {
  partition_ = esp_ota_get_next_update_partition(nullptr);
  if (partition_ == nullptr) {
    ESP_LOGE(kTag, "no OTA slot available to write into");
    return ESP_ERR_NOT_FOUND;
  }
  // Refuse before erasing, not after. esp_ota_write bounds-checks against the
  // partition, so an oversized image cannot overrun the slot -- but it fails
  // only after up to a whole slot has been erased, with an
  // ESP_ERR_INVALID_SIZE that names neither number. When the feeder supplied a
  // Content-Length there is no reason to pay that. When it did not, total_ is
  // 0 and the size is genuinely unknowable here, so esp_ota_write's own check
  // is the honest backstop.
  if (total_ > 0 && total_ > partition_->size) {
    ESP_LOGE(kTag, "image is %u bytes; slot %s holds %u",
             static_cast<unsigned>(total_), partition_->label,
             static_cast<unsigned>(partition_->size));
    return ESP_ERR_INVALID_SIZE;
  }

  // esp_ota_begin() refuses this too, but only while the boot record says so, and
  // only after the record of the image to go back to may have been touched.
  // CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE leaves the running image
  // ESP_OTA_IMG_PENDING_VERIFY until something confirms it (ota::mark_valid) --
  // a device with a five-minute verification window that is asked to install
  // twice in a row will hit this on the second attempt.
  bool readable = false;
  if (pending_verify(readable)) {
    ESP_LOGE(kTag,
             "cannot open a new slot: the running image has not yet been "
             "marked valid (rollback guard pending)");
    return ESP_ERR_OTA_ROLLBACK_INVALID_STATE;
  }

  // Before the first erase, and on this task, so a module can put its
  // hardware somewhere safe before the write begins — see ota_quiesce.hpp for
  // what a hook is and when it runs. This exists because the board Molt was
  // extracted from ran into a concrete failure: a push sent during playback
  // left an amplifier enabled with an undriven input after the update failed,
  // producing loud noise. Molt does not know what hardware a consumer has;
  // the hook list is how a consumer tells it what "safe" means for their
  // board.
  //
  // Here rather than in the HTTP handler: every path that writes firmware
  // goes through open_slot(), so putting it at the point of the erase means a
  // future feeder cannot forget to call it.
  run_quiesce_hooks();

  drop_record_of_other_image(partition_);

  // OTA_SIZE_UNKNOWN erases the whole partition, which is the only correct
  // choice when the feeder had no Content-Length to pass on.
  const std::size_t erase_size =
      total_ > 0 ? total_ : static_cast<std::size_t>(OTA_SIZE_UNKNOWN);
  const esp_err_t result = esp_ota_begin(partition_, erase_size, &handle_);
  if (result != ESP_OK) {
    ESP_LOGE(kTag, "esp_ota_begin failed: %s", esp_err_to_name(result));
    // esp_ota_begin() inserts its ops-list entry and writes *out_handle
    // *before* it erases the slot (see app_update/esp_ota_ops.c), so a
    // failure past that point -- most commonly the erase itself failing --
    // still leaves a live entry behind handle_. open_ is still false here,
    // so Session::abort() would skip it and that entry would leak for the
    // life of the device. Abort explicitly instead of relying on open_.
    (void)esp_ota_abort(handle_);
    handle_ = 0;
    return result;
  }
  open_ = true;
  ESP_LOGI(kTag, "writing %s image into slot %s (%u bytes expected)",
           prefix_.info().version.c_str(), partition_->label,
           static_cast<unsigned>(total_));
  return ESP_OK;
}

esp_err_t Session::write_to_flash(const uint8_t* data, std::size_t length) {
  if (length == 0) return ESP_OK;
  const esp_err_t result = esp_ota_write(handle_, data, length);
  if (result != ESP_OK) {
    ESP_LOGE(kTag, "esp_ota_write failed at %u bytes: %s",
             static_cast<unsigned>(written_), esp_err_to_name(result));
    return result;
  }
  written_ += length;
  return ESP_OK;
}

esp_err_t Session::write(const uint8_t* data, std::size_t length) {
  if (finished_) return ESP_ERR_INVALID_STATE;
  if (data == nullptr || length == 0) return ESP_OK;

  if (!prefix_.ready()) {
    prefix_.feed(data, length);
    if (!prefix_.ready()) {
      // Still short of a verdict. Nothing has been erased, and the bytes are
      // held in the inspector rather than dropped.
      return ESP_OK;
    }
    if (prefix_.verdict() != ImageVerdict::Ok) {
      ESP_LOGE(kTag, "rejecting upload: %s (project=%s version=%s)",
               image_verdict_message(prefix_.verdict()),
               prefix_.info().project_name.c_str(),
               prefix_.info().version.c_str());
      return ESP_ERR_INVALID_VERSION;
    }

    const esp_err_t opened = open_slot();
    if (opened != ESP_OK) return opened;

    // The inspected bytes are image bytes too. Write the held-back prefix
    // first, then only the part of this chunk that was not absorbed into it -
    // writing the whole chunk here would duplicate the overlap and corrupt
    // an image that would then pass every later check.
    const esp_err_t prefix_written =
        write_to_flash(prefix_.buffer(), kImagePrefixBytes);
    if (prefix_written != ESP_OK) return prefix_written;

    const std::size_t consumed = prefix_.consumed_from_last_chunk();
    data += consumed;
    length -= consumed;
  }

  if (!open_) return ESP_ERR_INVALID_STATE;
  const esp_err_t result = write_to_flash(data, length);
  if (result != ESP_OK) return result;

  if (total_ > 0) {
    const int percent = static_cast<int>(written_ * 100 / total_);
    if (percent != published_percent_) {
      published_percent_ = percent;
      publish(Phase::Receiving);
    }
  } else if (published_percent_ < 0) {
    // Unknown size: one publish so a consumer's handler has something to show
    // for Receiving, then nothing further to say until the phase changes.
    published_percent_ = 0;
    publish(Phase::Receiving);
  }
  return ESP_OK;
}

esp_err_t Session::finish() {
  if (finished_) return ESP_ERR_INVALID_STATE;
  if (!open_) {
    // The upload ended before the image could even be judged.
    ESP_LOGE(kTag, "upload ended after %u bytes, before a full header",
             static_cast<unsigned>(prefix_.buffered()));
    return ESP_ERR_INVALID_SIZE;
  }

  // Set before esp_ota_end() is even called, not to forbid a retry -- there
  // is nothing left to retry. esp_ota_end() removes and frees the ops-list
  // entry behind `handle_` on every path, success or failure (see
  // app_update/esp_ota_ops.c, its LIST_REMOVE/free in cleanup), so calling it
  // again on the same handle would only fail to find it. And when it does
  // fail, the reason is that the bytes already written are wrong -- a
  // truncated or corrupted transfer the header could not have caught --
  // which finalising the same slot again cannot repair.
  publish(Phase::Writing);
  finished_ = true;
  open_ = false;
  // Held until this returns: the slot is not free before it is judged.
  struct Release {
    ~Release() { g_writer.store(nullptr); }
  } release;

  esp_err_t result = esp_ota_end(handle_);
  handle_ = 0;
  if (result != ESP_OK) {
    // ESP_ERR_OTA_VALIDATE_FAILED here means the image's own hash did not
    // check out - a truncated or corrupted transfer that the header could not
    // have caught.
    ESP_LOGE(kTag, "esp_ota_end rejected the image: %s",
             esp_err_to_name(result));
    return result;
  }

  result = esp_ota_set_boot_partition(partition_);
  if (result != ESP_OK) {
    ESP_LOGE(kTag, "esp_ota_set_boot_partition failed: %s",
             esp_err_to_name(result));
    return result;
  }
  ESP_LOGW(kTag, "slot %s armed with %u bytes; reboot to verify",
           partition_->label, static_cast<unsigned>(written_));
  publish(Phase::Armed);
  return ESP_OK;
}

void Session::abort() {
  if (!open_) return;
  open_ = false;
  ESP_LOGW(kTag, "update aborted after %u bytes",
           static_cast<unsigned>(written_));
  // esp_ota_abort releases the handle without arming the slot. The partition
  // is left partially erased, which is harmless: it is not the running slot,
  // and the next update erases it again before writing.
  (void)esp_ota_abort(handle_);
  handle_ = 0;
  g_writer.store(nullptr);
}

}  // namespace ota
