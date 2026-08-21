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
