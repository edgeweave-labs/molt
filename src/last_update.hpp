#pragma once

#include <esp_partition.h>

// Internal to Molt: the writing side of molt::ota::last_update() (molt/ota.hpp).
//
// The record is about one image, the last one that was armed, and names it by what
// it says of itself: its version and the digest of its build. It is kept in NVS
// and not worked out from the boot records, because those name a slot, and what
// is in the slot changes with the next download. Every failure to read or write
// it errs on the side of offering an update once more.
namespace molt::ota {

// `slot` was just armed. To be called after the boot record is written: a power
// cut in between then leaves an unrecorded trial, not a trial that never was.
void record_armed(const esp_partition_t* slot);

// The armed update, if there is one, is about to be replaced or taken back, not
// for a fault of its own. Also counts a trial that ended, so call it while the
// boot records still say so.
void record_replaced();

// The running image was judged unfit, by itself.
void record_given_up();

// The running image was confirmed.
void record_confirmed();

}  // namespace molt::ota
