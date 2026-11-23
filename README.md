# Molt

Molt is firmware update machinery for ESP32 devices: it downloads an image,
judges it before erasing anything, writes it into the inactive slot, and
decides on the next boot whether the new image earned the right to stay.

Include the public API with:

```cpp
#include <molt/ota.hpp>
```

## What a device chooses

Molt has no all-or-nothing mode. A device uses the parts it wants:

- **Progress reporting** — `ota::set_progress_handler`. Left unset, nothing is
  reported and nothing is paid for.
- **Physical confirmation** — `ota::request_confirm`. A device that never calls
  it does not link it.
- **Request headers** — `ota::set_request_headers_hook`, for a bearer token or
  anything else the firmware host requires.
- **Pushed updates** — `ota::PushUpdate`, for a device that is *sent* the
  image by a remote sender instead of pulling it (see below).
- **Remote log** — `remote_log::install` / `remote_log::read`, a RAM ring
  buffer of what the device logged (see below).
- **Update source** — `ota::check_http_manifest(url)` or
  `ota::check_github_release(owner_repo, asset_suffix)`. Both return the same
  `ota::ReleaseInfo`; a device calls whichever it configured, and does not link
  the other.

Endpoints are function arguments, never Kconfig. Molt has no build-time
options at all: anything a device gets to decide, it decides by what it calls
and what it passes.

## Wiring it up

At startup, before anything might trigger a pull: set the handlers a device
wants (`ota::set_progress_handler`, `ota::set_request_headers_hook`,
`ota::register_quiesce_hook` for each module that has hardware to put away
before a write begins), then run the rollback guard early — before the rest
of the device decides the image is "up", so a boot that never gets there
still resolves instead of leaving the image PENDING_VERIFY forever:

```cpp
bool readable = false;
const bool pending = ota::pending_verify(readable);
const ota::RollbackDecision decision = ota::rollback_decision(
    readable, pending, renders_something, has_network);
switch (decision) {
  case ota::RollbackDecision::MarkValid: ota::mark_valid(); break;
  case ota::RollbackDecision::Rollback:  ota::rollback_and_reboot(); break;
  case ota::RollbackDecision::None:      break;
}
```

With `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` set, an update cannot start until
the running image has been confirmed (`ota::mark_valid`) — `pull_from_url`
reports `PullResult::RollbackPending` until then.

`esp_crt_bundle_attach` is referenced unconditionally by every path that makes
an HTTPS request, so `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE` must stay enabled in
the consuming project; Molt does not check for it.

### Partition table

Molt needs at least two OTA slots, or one OTA slot plus a `factory`
partition — with only one OTA slot and no factory, the very first update
succeeds and every one after it is refused. Call `ota::slot_layout()` at
startup and log it: it reports `ota_slot_count`, `has_factory`,
`rollback_possible`, `can_receive_update`, and the smallest slot's size
(the real ceiling on image size), so a table that cannot sustain updates or
cannot roll back is visible before it matters rather than after.

## Pushed updates

`ota::PushUpdate` is the feeder for a device whose image arrives from a
remote sender, in order, in pieces of the sender's choosing:

```cpp
static ota::PushUpdate push;
push.begin(total_bytes);            // refusals decided before any byte arrives
push.write(piece, piece_length);    // judged before the slot is erased
push.finish();                      // validates, arms the new slot; you reboot
push.abort();                       // safe at any point
ota::PushUpdate::status();          // running slot name, image version, "still pending confirmation?", "was an update rejected?"
ota::PushUpdate::confirm();         // once the new image has proven itself
ota::PushUpdate::report_boot();     // log the layout and the running slot/image at boot
```

`begin` refuses with `ESP_ERR_INVALID_STATE` (an update is already active),
`ESP_ERR_NOT_SUPPORTED` (fewer than two OTA slots), `ESP_ERR_INVALID_ARG`
(zero bytes) or `ESP_ERR_INVALID_SIZE` (larger than the smallest slot). The
decision is the pure `ota::judge_push_begin`, covered by the host tests. A
wrong file, chip or project is rejected by the first `write` with
`ESP_ERR_INVALID_VERSION`, before anything is erased. The `factory` partition
is never written. A consumer never needs to call `esp_ota_*` itself.

`confirm()` marks the running image valid only while it is pending, so it is
harmless to call on every healthy boot; call it where the device decides the
new image has earned the right to stay.

## Booting the factory image

`ota::boot_factory()` points the bootloader at the `factory` partition so the
next reset boots it; it does not reboot, so a caller that must deliver a reply
first can reboot afterwards. It is the recovery path for a device that has to
be brought back to a known image (for instance a minimal one that can receive
a fresh update). It returns `ESP_OK` when switched, `ESP_ERR_NOT_FOUND` when
the partition table has no factory partition, and `ESP_ERR_INVALID_STATE` when
the running image already is the factory image. The decision is the pure
`ota::judge_boot_factory`, covered by the host tests. Molt boots the factory
partition here but still never writes it. Getting from factory back to an OTA
slot is an ordinary update.

## Remote log

`remote_log::install(ring_bytes)` hooks `esp_log_set_vprintf`: everything
`ESP_LOG` prints is also copied into a ring buffer in internal RAM, and the
serial output is unchanged. `remote_log::read` returns lines by sequence
number so a reader can follow along without gaps or repeats, and reports how
many lines it was too slow to catch (`dropped`) and whether the device
rebooted since the last read (`reset`, via a per-boot `epoch`). Lines are
cleaned before they are stored: colour escapes are removed, control characters
dropped, non-ASCII bytes become `?`, and a line is cut at
`MOLT_LOG_MAX_LINE`. With `install` the buffer is ordinary RAM, so a deep
sleep or a reboot empties it.

To keep the log across a restart, use `remote_log::install_persistent` and put
the store in memory the restart does not clear (on ESP-IDF, `RTC_NOINIT_ATTR`):

```cpp
RTC_NOINIT_ATTR static remote_log::PersistentStore<4096> g_log;   // slow RTC memory is 8 KB on an ESP32-S3
remote_log::install_persistent(g_log);                            // first thing in app_main
```

After a soft reset, a panic, a watchdog reset or a deep sleep the next boot
finds the previous run's lines still there and `remote_log::read` returns them
(the new epoch makes a reader restart from the oldest retained line; sequence
numbers keep counting). A separator line starts every run:
`=== boot #N reset=<reason> kept=<lines> ===`. The state is checked (magic,
size, checksum, and the bytes must be plain log text) before it is trusted, so
after a power loss, when RTC memory holds garbage, the log simply starts empty
(boot #1, `reset=power_on`). A reset that lands in the middle of the header
refresh costs the whole log; one in the middle of a write costs that line.
`remote_log::boot_count()` is the number after `#`, and
`reset_reason::name()` (`molt/reset_reason.hpp`) is the ESP-IDF reset reason as
a short stable name.

The ring itself is plain C (`molt/logring.h`, no ESP-IDF, no heap) and is
tested on the host; `remote_log` is the thin ESP-IDF part that feeds it.
Serialising the result for a transport is the consumer's job.

## Development

Run the host checks with:

```sh
tests/host/run.sh
```

Prove the public headers compile against ESP-IDF with:

```sh
cd examples/component-smoke && idf.py build
```

## Licence

Apache-2.0.
