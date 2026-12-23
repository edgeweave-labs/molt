// Molt's own update code on ESP-IDF's own esp_ota_ops.c, over a flash that can
// lose power. See fake_device.hpp.
#include "fake_device.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include <esp_ota_ops.h>
#include <esp_system.h>
#include <nvs.h>

#include "molt/ota.hpp"
#include "molt/ota_layout.hpp"
#include "molt/ota_progress.hpp"
#include "molt/ota_push.hpp"
#include "molt/ota_session.hpp"

namespace {

constexpr std::uint32_t kSlot = 0x40000;

esp_err_t push(const std::vector<std::uint8_t>& bytes) {
  molt::ota::PushUpdate update;
  esp_err_t result = update.begin(bytes.size());
  for (std::size_t at = 0; result == ESP_OK && at < bytes.size(); at += 1000) {
    result = update.write(bytes.data() + at, std::min<std::size_t>(1000, bytes.size() - at));
  }
  return result == ESP_OK ? update.finish() : result;
}

void push_and_restart(const std::vector<std::uint8_t>& bytes) {
  EXPECT_EQ(push(bytes), ESP_OK);
  esp_restart();
}

void confirm() { EXPECT_EQ(molt::ota::PushUpdate::confirm(), ESP_OK); }

// A device that was updated from its factory image to `version`, confirmed.
void device_running(const std::string& version) {
  fake::new_device(kSlot, kSlot);
  fake::flash("factory", fake::image("factory"));
  fake::boot([&] { push_and_restart(fake::image(version)); });
  fake::boot(confirm);
}

}  // namespace

HOST_TEST(device_update_boots_the_new_image_and_keeps_it_once_confirmed) {
  device_running("1.0.0");
  const fake::Boot update = fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  EXPECT_EQ(update.version, "1.0.0");
  EXPECT_TRUE(update.end == fake::End::Restarted);
  EXPECT_EQ(fake::boot([] {
    EXPECT_TRUE(molt::ota::PushUpdate::status().pending);
    confirm();
    EXPECT_TRUE(!molt::ota::PushUpdate::status().pending);
  }).version, "2.0.0");
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
}

HOST_TEST(device_update_never_confirmed_goes_back_to_the_previous_image) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");  // resets without confirming
  EXPECT_EQ(fake::boot([] {
    // One reset: it may have been somebody at the power switch.
    EXPECT_TRUE(molt::ota::PushUpdate::status().last_update.went_back);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.rejected);
    EXPECT_EQ(molt::ota::last_update().version, "2.0.0");
  }).version, "1.0.0");
}

// Whatever the flash was doing when the power went, the next boot starts a
// whole image: the old one, or the new one once it was armed.
HOST_TEST(device_update_survives_a_power_cut_at_every_flash_operation) {
  device_running("1.0.0");
  int cuts = 0;
  for (int cut = 1;; ++cut) {
    device_running("1.0.0");
    const fake::Boot update = fake::boot([] { push_and_restart(fake::image("2.0.0", 20000)); }, cut);
    if (update.end == fake::End::Restarted) break;
    EXPECT_TRUE(update.end == fake::End::PowerLost);
    ++cuts;
    // Armed already, if the power went while Molt took a note of it.
    if (fake::boot([] {}).version == "2.0.0") EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
    // And the device can still be updated.
    fake::boot([] { push_and_restart(fake::image("3.0.0")); });
    EXPECT_EQ(fake::boot(confirm).version, "3.0.0");
  }
  EXPECT_TRUE(cuts > 10);
}

HOST_TEST(device_confirm_survives_a_power_cut_at_every_flash_operation) {
  for (int cut = 1;; ++cut) {
    device_running("1.0.0");
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    if (fake::boot(confirm, cut).end == fake::End::Returned) break;
    const std::string version = fake::boot([] {}).version;
    EXPECT_TRUE(version == "1.0.0" || version == "2.0.0");
  }
}

// A device that says "updated" while the bootloader is about to undo it is
// worse than one that says it failed.
HOST_TEST(device_confirm_says_so_when_the_image_could_not_be_marked_valid) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::boot([] {
    fake::break_flash_of("otadata");
    EXPECT_TRUE(molt::ota::PushUpdate::confirm() != ESP_OK);
    EXPECT_TRUE(molt::ota::PushUpdate::status().pending);
    // The flash recovers: the caller, who now knows, can call it again.
    fake::break_flash(false);
    EXPECT_EQ(molt::ota::PushUpdate::confirm(), ESP_OK);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().pending);
  });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
}

// The same, but the record was erased before the write failed: nothing says
// "pending" any more, and the next reset goes to the previous image.
HOST_TEST(device_confirm_that_lost_the_boot_record_is_not_a_success) {
  for (int cut = 0;; ++cut) {
    device_running("1.0.0");
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    const fake::Boot confirming = fake::boot([] {
      fake::break_writes_to("otadata");
      EXPECT_TRUE(molt::ota::PushUpdate::confirm() != ESP_OK);
      EXPECT_TRUE(molt::ota::PushUpdate::confirm() != ESP_OK);
      EXPECT_TRUE(molt::ota::PushUpdate::status().pending);
      fake::break_flash(false);
      // Not confirmed yet: as for any such image, no update may start, and it
      // would take the place of the image to go back to.
      EXPECT_EQ(push(fake::image("3.0.0")), ESP_ERR_OTA_ROLLBACK_INVALID_STATE);
      EXPECT_EQ(molt::ota::PushUpdate::confirm(), ESP_OK);
      EXPECT_TRUE(!molt::ota::PushUpdate::status().pending);
    }, cut);
    if (confirming.end == fake::End::Returned) {
      EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
      EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
      if (cut > 0) break;
      continue;
    }
    const std::string version = fake::boot([] {}).version;
    EXPECT_TRUE(version == "1.0.0" || version == "2.0.0");
  }
}

// The second attempt got as far as writing the record anew, not to marking it.
HOST_TEST(device_confirm_is_unfinished_until_the_record_says_valid) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::boot([] {
    fake::break_writes_to("otadata");
    EXPECT_TRUE(molt::ota::mark_valid() != ESP_OK);
    fake::break_flash(false);
    // Exactly what that attempt leaves behind.
    EXPECT_EQ(esp_ota_set_boot_partition(esp_ota_get_running_partition()), ESP_OK);
    EXPECT_TRUE(molt::ota::PushUpdate::status().pending);
    EXPECT_EQ(molt::ota::mark_valid(), ESP_OK);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().pending);
  });
  fake::boot([] {});
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
}

// boot_factory() leaves no record either, but on purpose.
HOST_TEST(device_confirm_does_not_undo_boot_factory) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::boot([] {
    fake::break_flash_of("otadata");
    EXPECT_TRUE(molt::ota::mark_valid() != ESP_OK);
    fake::break_flash(false);
    EXPECT_EQ(molt::ota::boot_factory(), ESP_OK);
    EXPECT_EQ(molt::ota::mark_valid(), ESP_OK);
  });
  EXPECT_EQ(fake::boot([] {}).slot, "factory");
}

HOST_TEST(device_rolls_back_an_image_whose_boot_record_is_lost) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  EXPECT_TRUE(fake::boot([] {
    fake::break_writes_to("otadata");
    EXPECT_TRUE(molt::ota::mark_valid() != ESP_OK);
    molt::ota::rollback_and_reboot();
  }).end == fake::End::Restarted);
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

// ... and the device remembers it, although no boot record tells of the image.
HOST_TEST(device_remembers_a_verdict_given_after_the_boot_record_was_lost) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::boot([] {
    fake::break_writes_to("otadata");
    EXPECT_TRUE(molt::ota::mark_valid() != ESP_OK);
    molt::ota::rollback_and_reboot();
  });
  for (int i = 0; i < 2; ++i) {
    EXPECT_EQ(fake::boot([] {
      EXPECT_TRUE(molt::ota::last_update().rejected);
      EXPECT_EQ(molt::ota::last_update().version, "2.0.0");
    }).version, "1.0.0");
  }
}

// Confirming rewrites the boot record. When the power goes on the way, the update
// is undone, and the device says so.
HOST_TEST(device_says_that_an_update_was_undone_while_it_was_confirmed) {
  int undone = 0;
  for (int cut = 1;; ++cut) {
    device_running("1.0.0");
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    if (fake::boot(confirm, cut).end == fake::End::Returned) break;
    for (int i = 0; i < 2; ++i) {
      if (fake::boot([] {
            if (molt::ota::running_slot_name() != "ota_0") return;
            EXPECT_TRUE(molt::ota::last_update().went_back);
            EXPECT_TRUE(!molt::ota::last_update().rejected);
            EXPECT_EQ(molt::ota::last_update().version, "2.0.0");
          }).version == "1.0.0") ++undone;
    }
  }
  EXPECT_TRUE(undone > 4);
}

// The verdict is kept before the boot record is changed: once that says "invalid",
// it is too late to count the image among those that merely did not get to one.
HOST_TEST(device_remembers_a_verdict_before_it_acts_on_it) {
  int rejected = 0;
  for (int cut = 1;; ++cut) {
    device_running("1.0.0");
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    const fake::Boot giving_up = fake::boot([] { molt::ota::rollback_and_reboot(); }, cut);
    fake::boot([] {
      esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
      const esp_partition_t* slot = esp_partition_find_first(
          ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
      if (esp_ota_get_state_partition(slot, &state) != ESP_OK || state != ESP_OTA_IMG_INVALID) return;
      EXPECT_TRUE(molt::ota::last_update().rejected);
      esp_restart();
    }).end == fake::End::Restarted ? ++rejected : 0;
    if (giving_up.end == fake::End::Restarted) break;
  }
  EXPECT_TRUE(rejected > 0);
}

// The verdict is that the image must not stay. That its record could not be
// changed, or was lost half way, does not turn it into one that may.
HOST_TEST(device_rolls_back_although_the_boot_record_cannot_be_written) {
  for (const bool erases : {true, false}) {
    device_running("1.0.0");
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    EXPECT_TRUE(fake::boot([&] {
      if (erases) fake::break_writes_to("otadata");
      else fake::break_flash_of("otadata");
      molt::ota::rollback_and_reboot();
    }).end == fake::End::Restarted);
    EXPECT_EQ(fake::boot([] {
      EXPECT_TRUE(molt::ota::PushUpdate::status().last_update.rejected);
      EXPECT_EQ(molt::ota::last_update().version, "2.0.0");
    }).version, "1.0.0");
  }
}

// Nothing to go back to: the image stays, and may still be confirmed.
HOST_TEST(device_stays_in_an_image_that_has_no_other_to_go_back_to) {
  fake::new_device(0, kSlot);
  fake::flash("ota_0", fake::image("1.0.0"));
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::damage("ota_0");
  EXPECT_TRUE(fake::boot([] {
    molt::ota::rollback_and_reboot();
    EXPECT_TRUE(molt::ota::PushUpdate::status().pending);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.rejected);
    confirm();
  }).end == fake::End::Returned);
  EXPECT_EQ(fake::boot([] { EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.went_back); }).version, "2.0.0");
}

// A verdict that could not be carried out: the image still runs, so nothing went
// back yet.
HOST_TEST(device_does_not_call_the_running_image_rejected) {
  device_running("1.0.0");
  const auto still_here = [] {
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.went_back);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.rejected);
  };
  EXPECT_TRUE(fake::boot([&] {
    fake::break_flash_of("otadata");
    molt::ota::rollback_and_reboot();
    still_here();
  }).end == fake::End::Returned);
  EXPECT_EQ(fake::boot(still_here).version, "1.0.0");
}

// Two installs by the four ESP-IDF calls, as an earlier Molt made them: both boot
// records name the same slot. After one reset the first says "aborted" and the
// second, the current one, "pending".
HOST_TEST(device_confirms_by_the_boot_record_that_is_current) {
  fake::new_device(kSlot, kSlot);
  fake::flash("factory", fake::image("factory"));
  fake::boot([] {
    for (const char* version : {"2.0.0", "2.0.1"}) {
      const std::vector<std::uint8_t> bytes = fake::image(version);
      const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
      esp_ota_handle_t handle = 0;
      EXPECT_EQ(esp_ota_begin(slot, bytes.size(), &handle), ESP_OK);
      EXPECT_EQ(esp_ota_write(handle, bytes.data(), bytes.size()), ESP_OK);
      EXPECT_EQ(esp_ota_end(handle), ESP_OK);
      EXPECT_EQ(esp_ota_set_boot_partition(slot), ESP_OK);
    }
  });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.1");
  EXPECT_EQ(fake::boot([] {
    EXPECT_TRUE(molt::ota::PushUpdate::status().pending);
    EXPECT_EQ(push(fake::image("3.0.0")), ESP_ERR_OTA_ROLLBACK_INVALID_STATE);
    EXPECT_EQ(molt::ota::mark_valid(), ESP_OK);
    EXPECT_TRUE(!molt::ota::PushUpdate::status().pending);
  }).version, "2.0.1");
  EXPECT_EQ(fake::boot([] {}).version, "2.0.1");
  EXPECT_EQ(fake::boot([] {}).version, "2.0.1");
}

// "New" is what a record says before its image starts. On the image that runs it
// means that the next start is a trial, whatever this one was.
HOST_TEST(device_confirms_an_image_whose_record_was_written_anew) {
  // A factory partition without an image: ota_0 runs, and has no record at first.
  fake::new_device(kSlot, kSlot);
  fake::flash("ota_0", fake::image("1.0.0"));
  fake::boot([] {
    EXPECT_TRUE(!molt::ota::PushUpdate::status().pending);
    EXPECT_EQ(esp_ota_set_boot_partition(esp_ota_get_running_partition()), ESP_OK);
    EXPECT_TRUE(molt::ota::PushUpdate::status().pending);
    confirm();
    EXPECT_TRUE(!molt::ota::PushUpdate::status().pending);
  });
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

HOST_TEST(device_confirm_does_not_guess_when_the_boot_records_cannot_be_read) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::boot([] {
    fake::break_reads_of("otadata");
    EXPECT_TRUE(molt::ota::mark_valid() != ESP_OK);
    fake::break_reads_of("");
    EXPECT_EQ(molt::ota::mark_valid(), ESP_OK);
  });
  EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
}

// The bootloader fell back to an image it has no record for, because the
// confirmed one cannot be loaded. The confirmed one's record must not vouch for
// what is written over it.
HOST_TEST(device_rolls_back_an_update_installed_by_an_image_without_a_record) {
  for (const bool other_way_round : {false, true}) {
    fake::new_device(0, kSlot);
    fake::flash("ota_0", fake::image("0.9.0"));
    if (other_way_round) {
      fake::boot([] { push_and_restart(fake::image("1.0.0")); });
      fake::boot(confirm);
    }
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    fake::boot([] {});  // not confirmed
    fake::boot([] {});
    fake::damage(other_way_round ? "ota_1" : "ota_0");
    EXPECT_EQ(fake::boot([] { push_and_restart(fake::image("2.1.0")); }).version, "2.0.0");
    EXPECT_EQ(fake::boot([] { EXPECT_TRUE(molt::ota::PushUpdate::status().pending); }).version, "2.1.0");
    EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
    EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
  }
}

HOST_TEST(device_confirm_has_nothing_to_do_on_an_image_that_is_not_pending) {
  fake::new_device(kSlot, kSlot);
  fake::flash("factory", fake::image("factory"));
  fake::boot(confirm);
  device_running("1.0.0");
  fake::boot(confirm);
}

// Molt never writes the factory partition, so a small rescue image there says
// nothing about how large an update may be.
HOST_TEST(device_update_may_be_larger_than_the_factory_partition) {
  fake::new_device(0x10000, kSlot);
  fake::flash("factory", fake::image("rescue"));
  const std::vector<std::uint8_t> large = fake::image("2.0.0", 0x20000);
  fake::boot([] { EXPECT_EQ(molt::ota::slot_layout().min_slot_bytes, static_cast<std::size_t>(kSlot)); });
  fake::boot([&] { push_and_restart(large); });
  EXPECT_EQ(fake::boot(confirm).version, "2.0.0");
}

// ESP-IDF keeps two boot records. A second update armed before the restart must
// not take the one that says where to go back to. Without a factory image, and
// running from ota_1, the bootloader would have only ota_0 left to try, forever.
HOST_TEST(device_keeps_its_way_back_when_updated_twice_before_a_restart) {
  for (int cut = 1;; ++cut) {
    fake::new_device(0, kSlot);
    fake::flash("ota_0", fake::image("0.9.0"));
    fake::boot([] { push_and_restart(fake::image("1.0.0")); });
    EXPECT_EQ(fake::boot(confirm).slot, "ota_1");
    const fake::Boot twice = fake::boot([] {
      EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
      push_and_restart(fake::image("2.0.1"));
    }, cut);
    const bool done = twice.end == fake::End::Restarted;
    if (done) EXPECT_EQ(fake::boot([] {}).version, "2.0.1");
    // Nothing is ever confirmed, so whatever the power cut left behind has to
    // end at the image that was.
    fake::boot([] {});
    EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
    if (done) break;
  }
}

// The same record is at stake when the bootloader could not load an update and
// went back by itself: the current record is then still the broken image's.
HOST_TEST(device_keeps_its_way_back_when_updated_right_after_a_failed_start) {
  fake::new_device(0, kSlot);
  fake::flash("ota_0", fake::image("0.9.0"));
  fake::boot([] { push_and_restart(fake::image("1.0.0")); });
  EXPECT_EQ(fake::boot(confirm).slot, "ota_1");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::flash("ota_0", {0xE9, 0, 0, 0});
  EXPECT_EQ(fake::boot([] { push_and_restart(fake::image("2.0.1")); }).version, "1.0.0");
  EXPECT_EQ(fake::boot([] {}).version, "2.0.1");  // never confirmed
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

// With three slots the update may go to neither of the two: the broken image's
// record must then stay, or an old confirmed one would vouch for the new image.
HOST_TEST(device_rolls_back_an_unconfirmed_image_in_a_table_of_three_slots) {
  fake::new_device({{"otadata", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0x2000},
                    {"ota_0", ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, kSlot},
                    {"ota_1", ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, kSlot},
                    {"ota_2", ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_2, kSlot}});
  fake::flash("ota_0", fake::image("0.9.0"));
  fake::boot([] { push_and_restart(fake::image("1.0.0")); });
  fake::boot([] {
    confirm();
    push_and_restart(fake::image("1.1.0"));
  });
  EXPECT_EQ(fake::boot([] {
    confirm();
    push_and_restart(fake::image("2.0.0"));
  }).slot, "ota_2");
  fake::flash("ota_0", {0xE9, 0, 0, 0});
  EXPECT_EQ(fake::boot([] { push_and_restart(fake::image("2.1.0")); }).slot, "ota_1");
  EXPECT_EQ(fake::boot([] {}).version, "2.1.0");  // never confirmed
  EXPECT_TRUE(fake::boot([] {}).version != "2.1.0");
}

// Installed by cable after all: it runs, so nobody should read that it was undone.
HOST_TEST(device_does_not_call_the_running_image_rejected_in_another_slot) {
  fake::new_device(kSlot, kSlot);
  fake::flash("factory", fake::image("1.0.0"));
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::boot([] { molt::ota::rollback_and_reboot(); });
  EXPECT_EQ(fake::boot([] { EXPECT_TRUE(molt::ota::last_update().rejected); }).version, "1.0.0");
  fake::flash("factory", fake::image("2.0.0"));
  EXPECT_EQ(fake::boot([] {
    EXPECT_TRUE(!molt::ota::last_update().went_back);
    EXPECT_TRUE(!molt::ota::last_update().rejected);
    EXPECT_EQ(molt::ota::last_update().version, "");
  }).slot, "factory");
  // Another build of the same version is another image.
  fake::flash("factory", fake::image("2.0.0", 4096, 1));
  fake::boot([] { EXPECT_TRUE(molt::ota::last_update().rejected); });
}

// Replaced before it ever ran is not the same as tried and given up on.
HOST_TEST(device_does_not_call_a_replaced_update_rejected) {
  device_running("1.0.0");
  fake::boot([] {
    EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
    fake::break_flash_of("ota_1");
    EXPECT_TRUE(push(fake::image("2.0.1")) != ESP_OK);
  });
  fake::boot([] {
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.went_back);
    EXPECT_EQ(molt::ota::last_update().version, "");
    EXPECT_TRUE(esp_ota_get_last_invalid_partition() == nullptr);  // nor by IDF
  });
}

// ... nor when it was armed by the factory image, which has no record of its own.
HOST_TEST(device_does_not_call_a_replaced_update_rejected_in_factory) {
  fake::new_device(kSlot, kSlot);
  fake::flash("factory", fake::image("factory"));
  fake::boot([] {
    EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
    molt::ota::PushUpdate abandoned;
    const std::vector<std::uint8_t> next = fake::image("2.0.1");
    EXPECT_EQ(abandoned.begin(next.size()), ESP_OK);
    EXPECT_EQ(abandoned.write(next.data(), 2000), ESP_OK);
    abandoned.abort();
  });
  EXPECT_EQ(fake::boot([] {
    EXPECT_TRUE(!molt::ota::PushUpdate::status().last_update.went_back);
    push_and_restart(fake::image("2.0.1"));
  }).slot, "factory");
  EXPECT_EQ(fake::boot(confirm).version, "2.0.1");
}

// ... nor when the power goes on the way, between any two flash operations.
HOST_TEST(device_does_not_call_a_replaced_update_tried_after_a_power_cut) {
  for (const int slots : {2, 3}) {
    for (int cut = 1;; ++cut) {
      std::vector<fake::Slot> table = {{"otadata", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0x2000}};
      static const char* const kLabels[] = {"ota_0", "ota_1", "ota_2"};
      for (int i = 0; i < slots; ++i) {
        table.push_back({kLabels[i], ESP_PARTITION_TYPE_APP,
                         static_cast<esp_partition_subtype_t>(ESP_PARTITION_SUBTYPE_APP_OTA_0 + i), kSlot});
      }
      fake::new_device(table);
      fake::flash("ota_0", fake::image("1.0.0"));
      fake::boot([] {});
      const bool done = fake::boot([] {
        EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
        push_and_restart(fake::image("2.0.1"));
      }, cut).end == fake::End::Restarted;
      std::string ran;
      for (int i = 0; i < 2; ++i) {
        const fake::Boot next = fake::boot([&] {
          const molt::ota::LastUpdate last = molt::ota::last_update();
          EXPECT_TRUE(!last.rejected);
          // (It ran unrecorded when the power went right after it was armed.)
          EXPECT_TRUE(last.version == ran || last.version.empty());
        });
        if (next.version != "1.0.0") ran = next.version;
      }
      if (done) break;
    }
  }
}

HOST_TEST(device_allows_one_writer_at_a_time_whoever_it_is) {
  device_running("1.0.0");
  fake::boot([] {
    const std::vector<std::uint8_t> a = fake::image("2.0.0");
    const std::vector<std::uint8_t> b = fake::image("3.0.0");
    molt::ota::Session first(a.size());
    EXPECT_EQ(first.write(a.data(), 2000), ESP_OK);
    {
      molt::ota::Session second(b.size());
      EXPECT_EQ(second.write(b.data(), 2000), ESP_ERR_INVALID_STATE);
    }
    molt::ota::PushUpdate pushed;
    EXPECT_EQ(pushed.begin(b.size()), ESP_ERR_INVALID_STATE);
    // The refused one leaving does not free what the first still holds.
    molt::ota::Session third(b.size());
    EXPECT_EQ(third.write(b.data(), 2000), ESP_ERR_INVALID_STATE);
    EXPECT_EQ(first.write(a.data() + 2000, a.size() - 2000), ESP_OK);
    EXPECT_EQ(first.finish(), ESP_OK);
    esp_restart();
  });
  EXPECT_EQ(fake::boot(confirm).version, "2.0.0");
}

// Between arming an update and the restart, ESP-IDF's "current" boot record is
// the new image's. Confirming then must not vouch for an image that never ran.
HOST_TEST(device_mark_valid_speaks_for_the_running_image_only) {
  device_running("1.0.0");
  fake::boot([] {
    EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
    EXPECT_EQ(molt::ota::mark_valid(), ESP_OK);
    molt::ota::rollback_and_reboot();  // nothing here that failed: stays, and stays armed
  });
  EXPECT_EQ(fake::boot([] { EXPECT_TRUE(molt::ota::PushUpdate::status().pending); }).version, "2.0.0");
  EXPECT_EQ(fake::boot([] {}).version, "1.0.0");
}

// The bootloader tried it, could not load it, and went back by itself.
HOST_TEST(device_reports_an_update_the_bootloader_could_not_load) {
  device_running("1.0.0");
  fake::boot([] { push_and_restart(fake::image("2.0.0")); });
  fake::damage("ota_1");
  EXPECT_EQ(fake::boot([] { EXPECT_TRUE(molt::ota::PushUpdate::status().last_update.went_back); }).version, "1.0.0");
}

HOST_TEST(device_is_free_for_another_update_after_one_failed) {
  device_running("1.0.0");
  fake::boot([] {
    std::vector<std::uint8_t> damaged = fake::image("2.0.0");
    damaged[3000] ^= 1;
    EXPECT_EQ(push(damaged), ESP_ERR_OTA_VALIDATE_FAILED);
    {
      molt::ota::PushUpdate abandoned;
      const std::vector<std::uint8_t> whole = fake::image("2.0.0");
      EXPECT_EQ(abandoned.begin(whole.size()), ESP_OK);
      EXPECT_EQ(abandoned.write(whole.data(), 2000), ESP_OK);
    }
    fake::break_flash(true);
    EXPECT_TRUE(push(fake::image("2.0.0")) != ESP_OK);
    fake::break_flash(false);
    push_and_restart(fake::image("2.0.1"));
  });
  EXPECT_EQ(fake::boot(confirm).version, "2.0.1");
}

HOST_TEST(device_boot_factory_goes_to_factory_even_when_an_update_is_armed) {
  // From an update slot.
  device_running("1.0.0");
  fake::boot([] {
    EXPECT_EQ(molt::ota::boot_factory(), ESP_OK);
    esp_restart();
  });
  EXPECT_EQ(fake::boot([] { EXPECT_EQ(molt::ota::boot_factory(), ESP_ERR_INVALID_STATE); }).slot, "factory");
  // From factory, with an update waiting for the restart.
  fake::boot([] {
    EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
    EXPECT_EQ(molt::ota::boot_factory(), ESP_OK);
    esp_restart();
  });
  EXPECT_EQ(fake::boot([] {}).slot, "factory");
}

namespace {
std::vector<molt::ota::Phase> g_phases;
void remember(const molt::ota::Progress& progress) {
  if (g_phases.empty() || g_phases.back() != progress.phase) g_phases.push_back(progress.phase);
}
}  // namespace

// A pull reports Failed; whoever draws a progress bar for a push needs it too.
HOST_TEST(device_push_that_fails_ends_in_the_failed_phase) {
  device_running("1.0.0");
  fake::boot([] {
    molt::ota::set_progress_handler(remember);
    std::vector<std::uint8_t> damaged = fake::image("2.0.0");
    damaged[3000] ^= 1;
    EXPECT_TRUE(push(damaged) != ESP_OK);
    EXPECT_TRUE(g_phases.back() == molt::ota::Phase::Failed);
    g_phases.clear();
    std::vector<std::uint8_t> foreign = fake::image("2.0.0");
    foreign[0] = 'x';
    EXPECT_EQ(push(foreign), ESP_ERR_INVALID_VERSION);
    EXPECT_TRUE(g_phases.back() == molt::ota::Phase::Failed);
    g_phases.clear();
    molt::ota::PushUpdate abandoned;
    const std::vector<std::uint8_t> whole = fake::image("2.0.0");
    EXPECT_EQ(abandoned.begin(whole.size()), ESP_OK);
    EXPECT_EQ(abandoned.write(whole.data(), 2000), ESP_OK);
    abandoned.abort();
    EXPECT_TRUE(g_phases.back() == molt::ota::Phase::Failed);
  });
}

namespace {

// Blobs of one size, as many as there is room for: what is left then is not enough
// for Molt's record, but may be enough for ESP-IDF to look for more.
void fill_nvs(std::size_t blob_bytes) {
  const std::vector<std::uint8_t> blob(blob_bytes, 0x5a);
  nvs_handle_t handle;
  EXPECT_EQ(nvs_open("app", NVS_READWRITE, &handle), ESP_OK);
  esp_err_t result = ESP_OK;
  for (int i = 0; result == ESP_OK; ++i) {
    result = nvs_set_blob(handle, ("k" + std::to_string(i)).c_str(), blob.data(), blob.size());
  }
  EXPECT_EQ(result, ESP_ERR_NVS_NOT_ENOUGH_SPACE);
  nvs_close(handle);
}

// Changes the stored record behind Molt's back.
void change_record(const std::function<void(std::vector<std::uint8_t>&)>& change) {
  fake::boot([&] {
    nvs_handle_t handle;
    EXPECT_EQ(nvs_open("molt", NVS_READWRITE, &handle), ESP_OK);
    std::size_t length = 0;
    EXPECT_EQ(nvs_get_blob(handle, "last_update", nullptr, &length), ESP_OK);
    std::vector<std::uint8_t> bytes(length);
    EXPECT_EQ(nvs_get_blob(handle, "last_update", bytes.data(), &length), ESP_OK);
    change(bytes);
    EXPECT_EQ(nvs_set_blob(handle, "last_update", bytes.data(), bytes.size()), ESP_OK);
    nvs_close(handle);
  });
}

}  // namespace

// A question may be asked once a second. What cannot be stored must not wear out
// the flash that holds the Wi-Fi credentials too.
HOST_TEST(device_writes_once_when_there_is_no_room_for_the_record) {
  for (const std::size_t blob_bytes : {20, 40, 80, 200}) {
    const auto operations = [&](int questions) {
      device_running("1.0.0");
      fake::boot([] { push_and_restart(fake::image("2.0.0")); });
      fake::boot([&] { fill_nvs(blob_bytes); });
      return fake::boot([&] {
        for (int i = 0; i < questions; ++i) {
          const molt::ota::LastUpdate last = molt::ota::PushUpdate::status().last_update;
          EXPECT_TRUE(last.went_back);
          EXPECT_TRUE(!last.rejected);
          EXPECT_EQ(last.version, "2.0.0");
        }
      }).cut_points;
    };
    EXPECT_EQ(operations(50), operations(1));
  }
}

// Flash that fails says nothing about an update that was armed and never started.
HOST_TEST(device_makes_nothing_up_when_the_flash_fails) {
  device_running("1.0.0");
  fake::boot([] {
    EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
    fake::break_reads_of("otadata");
    EXPECT_TRUE(!molt::ota::last_update().went_back);
  });
  device_running("1.0.0");
  fake::boot([] {
    EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
    fake::break_flash_of("nvs");
    EXPECT_EQ(molt::ota::boot_factory(), ESP_OK);
    EXPECT_TRUE(!molt::ota::last_update().went_back);
  });
}

// Whoever pushes need not ask what became of the last one first.
HOST_TEST(device_counts_a_trial_nobody_asked_about) {
  device_running("1.0.0");
  for (unsigned i = 0; i < molt::ota::kUpdateTrials; ++i) {
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
  }
  fake::boot([] { EXPECT_TRUE(push(std::vector<std::uint8_t>(5000, 0xE9)) != ESP_OK); });
  fake::boot([] {
    molt::ota::PushUpdate abandoned;
    const std::vector<std::uint8_t> next = fake::image("2.0.1");
    EXPECT_EQ(abandoned.begin(next.size()), ESP_OK);
    EXPECT_EQ(abandoned.write(next.data(), 2000), ESP_OK);
  });
  fake::boot([] {
    EXPECT_TRUE(molt::ota::last_update().rejected);
    EXPECT_EQ(molt::ota::last_update().version, "2.0.0");
  });
}

// An older or a newer Molt may have left something else there.
HOST_TEST(device_ignores_a_record_it_does_not_know) {
  const std::function<void(std::vector<std::uint8_t>&)> changes[] = {
      [](std::vector<std::uint8_t>& bytes) { ++bytes[0]; },  // the format
      [](std::vector<std::uint8_t>& bytes) { bytes.pop_back(); },
      [](std::vector<std::uint8_t>& bytes) { bytes.push_back(0); },
  };
  for (const auto& change : changes) {
    device_running("1.0.0");
    fake::boot([] { push_and_restart(fake::image("2.0.0")); });
    fake::boot([] { molt::ota::rollback_and_reboot(); });
    fake::boot([] { EXPECT_TRUE(molt::ota::last_update().rejected); });
    change_record(change);
    fake::boot([] {
      EXPECT_TRUE(!molt::ota::last_update().went_back);
      push_and_restart(fake::image("2.0.1"));
    });
    fake::boot([] { molt::ota::rollback_and_reboot(); });
    fake::boot([] { EXPECT_EQ(molt::ota::last_update().version, "2.0.1"); });
  }
}

// The update that waits for the restart may only be erased after it was taken back:
// its boot record would start whatever is in the slot by then.
HOST_TEST(device_writes_nothing_when_the_way_back_cannot_be_secured) {
  device_running("1.0.0");
  fake::boot([] {
    EXPECT_EQ(push(fake::image("2.0.0")), ESP_OK);
    fake::break_flash_of("otadata");
    molt::ota::PushUpdate update;
    const std::vector<std::uint8_t> next = fake::image("2.0.1");
    EXPECT_EQ(update.begin(next.size()), ESP_OK);
    EXPECT_TRUE(update.write(next.data(), 2000) != ESP_OK);
  });
  EXPECT_EQ(fake::version_in("ota_1"), "2.0.0");
  EXPECT_EQ(fake::boot(confirm).version, "2.0.0");
}

// Asked for before the restart, factory stays what the next update goes back to.
HOST_TEST(device_goes_to_factory_as_asked_although_an_update_was_begun) {
  for (const bool armed : {false, true}) {
    device_running("1.0.0");
    fake::boot([&] {
      EXPECT_EQ(molt::ota::boot_factory(), ESP_OK);
      std::vector<std::uint8_t> next = fake::image("2.0.0");
      if (!armed) next[3000] ^= 1;
      EXPECT_EQ(push(next) == ESP_OK, armed);
    });
    if (armed) EXPECT_EQ(fake::boot([] {}).version, "2.0.0");
    EXPECT_EQ(fake::boot([] {}).slot, "factory");
  }
}
