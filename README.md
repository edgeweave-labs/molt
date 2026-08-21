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

With `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` set, an update cannot start until
the running image has been confirmed (`ota::mark_valid`) — `pull_from_url`
reports `PullResult::RollbackPending` until then.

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
