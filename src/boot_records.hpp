#pragma once

#include <esp_ota_ops.h>
#include <esp_partition.h>

// Internal to Molt. The two boot records ("otadata") ESP-IDF keeps, where its API
// does not say enough: esp_ota_get_state_partition() answers with the first record
// that names a slot, and the bootloader goes by the current one. Both can name
// the same slot, with different states.
namespace molt::ota {

// The state the bootloader sees for the running image. False when no record names
// it, which is normal for the factory image.
bool running_image_state(esp_ota_img_states_t& state);

// Whether a record the bootloader would still follow names `slot`.
bool has_usable_record(const esp_partition_t* slot);

// Whether the records can be read and none names `slot`, whatever its state. After
// an update was armed there is, until ESP-IDF rewrites it and the power goes
// between the erase and the write.
bool has_lost_its_record(const esp_partition_t* slot);

// Leaves the running image as the one the bootloader goes back to when the
// update about to be written fails. Only for a running image that is not on trial.
// Anything but ESP_OK: it could not be done, so do not write an update.
esp_err_t secure_way_back();

}  // namespace molt::ota
