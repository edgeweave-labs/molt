# Molt

Molt is firmware update machinery for ESP32 devices: it downloads an image,
judges it before erasing anything, writes it into the inactive slot, and
decides on the next boot whether the new image earned the right to stay.

It is an ESP-IDF component written in C++17. The decisions (is this the right
chip, does it fit, may this image stay) are pure functions that are tested on a
PC; the ESP-IDF part is thin.

## Status

Version 0.1.0, not tagged yet: the API may still change, so pin a commit. It
runs on ESP32-S3 devices. Nothing in the code is specific to a chip, but the
maintainers have not tried other ESP32 families on hardware.

Molt downloads over HTTPS only, the manifest included, and follows no redirect
to anything else. It checks that an image is complete and meant
for this chip and project; it does **not** check a signature. For that, enable
ESP-IDF's secure boot or signed app images (see [SECURITY.md](SECURITY.md)).

## Requirements

- ESP-IDF v5.5.2 or newer. CI uses the version in `.idf-version`.
- A partition table with two OTA slots; a `factory` partition besides them is
  optional (see [Partition table](#partition-table)).
- These settings in `sdkconfig.defaults`:

  ```
  CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
  CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y
  ```

  The first lets the bootloader return to the previous image when a new one is
  never confirmed; the second is needed for HTTPS.
- NVS, started with `nvs_flash_init()` before anything of Molt is used. Wi-Fi
  needs that too. Molt keeps one small record there, in a namespace of its own
  (see [When an update does not stay](#when-an-update-does-not-stay)).

## Quick start

Add Molt to `main/idf_component.yml`, with the full hash of the commit you
tested:

```yaml
dependencies:
  molt:
    git: https://github.com/edgeweave-labs/molt.git
    version: <commit hash>
```

A device that asks a server for a new version and installs it. The network must
be up before `check_and_update` runs:

```cpp
#include <molt/ota.hpp>
#include <molt/ota_pull.hpp>
#include <molt/ota_source.hpp>

void confirm_this_image() {            // call it once the device works as it should
  bool readable = false;
  if (!molt::ota::pending_verify(readable)) return;
  if (molt::ota::mark_valid() != ESP_OK) {
    // Not kept: the next reset goes back to the previous image. Do not report
    // the update as successful; call this again later.
  }
}

void check_and_update() {
  const molt::ota::ReleaseInfo release =
      molt::ota::check_http_manifest("https://example.com/firmware/manifest.json");
  if (release.ok && release.update_available) {
    molt::ota::start_pull(release.firmware_url);   // downloads, checks, then restarts
  }
}
```

The manifest is a small JSON file next to the firmware image:

```json
{"version": "1.2.0", "url": "https://example.com/firmware/app.bin", "notes": "What changed"}
```

`version` is compared with the version of the running image (`PROJECT_VER` in
your project), by its three numbers. So:

- Tag your releases, or set `PROJECT_VER`. Without either it is a commit hash,
  which is neither newer nor older than a release: such a device is never
  offered an update, and the check says that instead of "Up to date".
- A device on `2.0.0-rc1` is not offered `2.0.0`, for the numbers are the same.
  Install the final release by hand there, or give it a number of its own.
- Build the image with the version it is released under. A changed tree or build
  metadata (`2.0.0-dirty`, `2.0.0+b7`, `2.0.0-0-g1234abc`) does no harm. Any other
  difference does when the image turns out to be bad: see the known limits
  [below](#when-an-update-does-not-stay).

A complete project that compiles every part of Molt is in
`examples/component-smoke`:

```sh
git clone https://github.com/edgeweave-labs/molt.git
cd molt/examples/component-smoke
idf.py set-target esp32s3 build     # with ESP-IDF activated in the shell
```

The checkout must be in a folder named `molt`: ESP-IDF names a component after
its folder.

Include the public API with:

```cpp
#include <molt/ota.hpp>
```

Everything Molt declares lives in `molt::ota`, `molt::remote_log` or
`molt::reset_reason`. The old top-level `ota`, `remote_log` and
`reset_reason` still compile, but each use prints a deprecation prompt naming
the new qualifier, and they are removed in the release after next. A project
that has its own top-level `ota` (or `remote_log`, `reset_reason`) defines
`MOLT_NO_LEGACY_NAMESPACES` — in the build, or before the first Molt
include — and the short names are not declared at all. A forward declaration
of an old name (`namespace ota { struct Progress; }`) no longer matches
anything: delete it or qualify it (`molt::ota`).

## Public and internal headers

Public: every header under `include/molt/` — `ota*.hpp` (one unit each, plus
`ota.hpp` which gathers the device-facing entry points), `remote_log.hpp`,
`reset_reason.hpp`, and the plain-C ring `logring.h` (all names already
`molt`-prefixed, no ESP-IDF, no heap). These are the component's include
directory: nothing outside them is part of the API.

Internal: `src/last_update.hpp` and `src/boot_records.hpp`. They are the
writing side of `molt::ota::last_update()` and the boot records the device
tests share with ESP-IDF's own `esp_ota_ops.c`. Do not include them; they can
change without notice; unlike the short namespace names, they get no deprecation
period.

## What a device chooses

Molt has no all-or-nothing mode. A device uses the parts it wants:

- **Progress reporting** — `molt::ota::set_progress_handler`. Left unset, nothing is
  reported and nothing is paid for.
- **Physical confirmation** — `molt::ota::request_confirm`. A device that never calls
  it does not link it.
- **Request headers** — `molt::ota::set_request_headers_hook`, for a bearer token or
  anything else the firmware host requires.
- **Pushed updates** — `molt::ota::PushUpdate`, for a device that is *sent* the
  image by a remote sender instead of pulling it (see below).
- **Remote log** — `molt::remote_log::install` / `molt::remote_log::read`, a RAM ring
  buffer of what the device logged (see below).
- **Update source** — `molt::ota::check_http_manifest(url)` or
  `molt::ota::check_github_release(owner_repo, asset_suffix)`. Both return the same
  `molt::ota::ReleaseInfo`; a device calls whichever it configured, and does not link
  the other.

Endpoints are function arguments, never Kconfig. Molt has no build-time
options at all: anything a device gets to decide, it decides by what it calls
and what it passes.

## Wiring it up

At startup, before anything might trigger a pull: set the handlers a device
wants (`molt::ota::set_progress_handler`, `molt::ota::set_request_headers_hook`,
`molt::ota::register_quiesce_hook` for each module that has hardware to put away
before a write begins). Then start the rollback guard, as a task of its own:
early, so that a boot that hangs somewhere else still gets a verdict instead of
leaving the image PENDING_VERIFY forever, but with the verdict at the *end* of
an observation window. Asked right away, nothing has been drawn and no network
is up yet, and every update would be rolled back:

```cpp
void rollback_guard(void*) {
  bool readable = false;
  if (molt::ota::pending_verify(readable)) {
    vTaskDelay(pdMS_TO_TICKS(60'000));   // longer than a slow join of your network
    const bool renders = renders_something();
    switch (molt::ota::rollback_decision(readable, true, renders, has_network())) {
      case molt::ota::RollbackDecision::MarkValid:
        if (molt::ota::mark_valid() != ESP_OK) { /* not kept: say so, try again */ }
        break;
      case molt::ota::RollbackDecision::Rollback:
        // Works, but has no network: that may be the access point's fault. A plain
        // restart goes back too, and the release gets another try (three in all).
        if (renders) esp_restart();
        molt::ota::rollback_and_reboot();        // the image's own fault: never offered again
        break;
      case molt::ota::RollbackDecision::None:     break;
    }
  }
  vTaskDelete(nullptr);
}
```

### When an update does not stay

ESP-IDF starts an update once. Any reset before `molt::ota::mark_valid`, whatever the
cause, goes back to the previous image. An unattended device would now find
the same release on the server, install it and go back again, for ever. So the
update checks stop offering a release that this device has **rejected**:

- at once, when the image gave up on itself (`molt::ota::rollback_and_reboot`). So call
  that only for a fault of the image, and restart plainly for anything that may
  pass, such as a network that is down;
- when it was started three times (`molt::ota::kUpdateTrials`) and never confirmed. A
  single reset says nothing about the image: somebody may have pulled the plug
  during the minute it was on trial. It is then offered, and installed, again.

`molt::ota::last_update()` tells the two apart: `went_back` when the last update did not
stay, `rejected` when it is not to be tried again, and which version it was. Show
the first as "the update was undone", not as "the update is bad".
A newer version is offered as ever, a rejected `2.0.0-rc1` does not hide `2.0.0`, and
a `pull_from_url` or `start_pull` of your own installs whatever you pass it.

What is remembered is the image itself, its version and the digest of its build,
in NVS (namespace `molt`, one blob of 72 bytes). It is written when an update is
armed, when a trial has ended and when an update is confirmed. Asking writes at most
once after a reset; when there is no room, the answer is kept in RAM until the next.

- Call `nvs_flash_init()` before anything of Molt, `PushUpdate::report_boot()`
  included. Where NVS was not started, or has no room for the record, nothing counts
  as rejected: a release that fails is offered at every check, and an unattended
  device installs it every time. After NVS was erased (a factory reset) that
  happens once more. This is the lesser evil: the other way round, a good release
  would never arrive.
- Both images must use the same NVS partition, as they do anyway. An image built
  with an older Molt ignores the record.
- The server only gives a name, so a repaired image needs a new version: a second
  `2.0.0` is not offered to a device that rejected the first. An image has room
  for 31 characters of its version; releases that differ only after that count as
  the same one.

Known limits. In both, an unattended device installs a bad release and goes back, over
and over, until a good one is published:

- The version inside the image is not the one it is released under. Molt remembers
  the image and is offered a name, so it cannot tell that they belong together:
  released as `2.0.0`, and built as `2.0.0.17`, `2.0.0-rc1` (a candidate released
  without another build), `2.0.0-5-g1234abc` or a bare commit hash.
- A device follows two sources, or one that switches between two releases, and both
  releases are bad. Only the last update is remembered, so each makes the device
  forget the other.

With `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` set, an update cannot start until
the running image has been confirmed (`molt::ota::mark_valid`) — `pull_from_url`
reports `PullResult::RollbackPending` until then.

`esp_crt_bundle_attach` is referenced unconditionally by every path that makes
an HTTPS request, so `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE` must stay enabled in
the consuming project; Molt does not check for it.

### Partition table

Molt needs at least two OTA slots. With one slot and a `factory` partition an
update can only be pulled while the device runs from factory
(`molt::ota::boot_factory` gets it back there), and `molt::ota::PushUpdate` refuses such a
table; with one slot and no factory there is nowhere to write at all. Call `molt::ota::slot_layout()` at
startup and log it: it reports `ota_slot_count`, `has_factory`,
`rollback_possible`, `can_receive_update`, and the smallest OTA slot's
size (the real ceiling on image size; `factory` may be smaller), so a table that cannot sustain updates or
cannot roll back is visible before it matters rather than after.

## Pushed updates

`molt::ota::PushUpdate` is the feeder for a device whose image arrives from a
remote sender, in order, in pieces of the sender's choosing:

```cpp
static molt::ota::PushUpdate push;
push.begin(total_bytes);            // refusals decided before any byte arrives
push.write(piece, piece_length);    // judged before the slot is erased
push.finish();                      // validates, arms the new slot; you reboot
push.abort();                       // safe at any point
molt::ota::PushUpdate::status();          // running slot name, image version, "still pending confirmation?", "what became of the last update?"
molt::ota::PushUpdate::confirm();         // once the new image has proven itself
molt::ota::PushUpdate::report_boot();     // log the layout and the running slot/image at boot
```

`begin` refuses with `ESP_ERR_INVALID_STATE` (an update is already active, from
this or any other feeder),
`ESP_ERR_NOT_SUPPORTED` (fewer than two OTA slots), `ESP_ERR_INVALID_ARG`
(zero bytes) or `ESP_ERR_INVALID_SIZE` (larger than the smallest OTA slot). The
decision is the pure `molt::ota::judge_push_begin`, covered by the host tests. A
wrong file, chip or project is rejected by the first `write` with
`ESP_ERR_INVALID_VERSION`, before anything is erased. The `factory` partition
is never written. A consumer never needs to call `esp_ota_*` itself.

`confirm()` marks the running image valid only while it is pending, so it is
harmless to call on every healthy boot; call it where the device decides the
new image has earned the right to stay. It returns an `esp_err_t`: unless that
is `ESP_OK`, the next reset undoes the update, so tell the sender that and not
that the update succeeded.

A sender decides by itself what to push again. `status().last_update.went_back` tells
it that the last update did not stay, `status().last_update.version` which one that was,
and `status().last_update.rejected` that sending the same image again is not worth it; a
push of it is accepted all the same.

## Booting the factory image

`molt::ota::boot_factory()` points the bootloader at the `factory` partition so the
next reset boots it; it does not reboot, so a caller that must deliver a reply
first can reboot afterwards. It is the recovery path for a device that has to
be brought back to a known image (for instance a minimal one that can receive
a fresh update). It returns `ESP_OK` when switched, `ESP_ERR_NOT_FOUND` when
the partition table has no factory partition, and `ESP_ERR_INVALID_STATE` when
the running image already is the factory image and stays it over a reset. An
update that was armed and waits for the restart is taken back. The decision is the pure
`molt::ota::judge_boot_factory`, covered by the host tests. Molt boots the factory
partition here but still never writes it. Getting from factory back to an OTA
slot is an ordinary update.

## Remote log

`molt::remote_log::install(ring_bytes)` hooks `esp_log_set_vprintf`: everything
`ESP_LOG` prints is also copied into a ring buffer in internal RAM, and the
serial output is unchanged. `molt::remote_log::read` returns lines by sequence
number so a reader can follow along without gaps or repeats, and reports how
many lines it was too slow to catch (`dropped`) and whether the device
rebooted since the last read (`reset`, via a per-boot `epoch`). Lines are
cleaned before they are stored: colour escapes are removed, control characters
dropped, non-ASCII bytes become `?`, and a line is cut at
`MOLT_LOG_MAX_LINE`. With `install` the buffer is ordinary RAM, so a deep
sleep or a reboot empties it.

To keep the log across a restart, use `molt::remote_log::install_persistent` and put
the store in memory the restart does not clear (on ESP-IDF, `RTC_NOINIT_ATTR`):

```cpp
RTC_NOINIT_ATTR static molt::remote_log::PersistentStore<4096> g_log;   // slow RTC memory is 8 KB on an ESP32-S3
molt::remote_log::install_persistent(g_log);                            // first thing in app_main
```

After a soft reset, a panic, a watchdog reset or a deep sleep the next boot
finds the previous run's lines still there and `molt::remote_log::read` returns them
(the new epoch makes a reader restart from the oldest retained line; sequence
numbers keep counting). A separator line starts every run:
`=== boot #N reset=<reason> kept=<lines> ===`. The state is checked (magic,
size, checksum, and the bytes must be plain log text) before it is trusted, so
after a power loss, when RTC memory holds garbage, the log simply starts empty
(boot #1, `reset=power_on`). A reset that lands in the middle of the header
refresh costs the whole log; one in the middle of a write costs that line.
`molt::remote_log::boot_count()` is the number after `#`, and
`molt::reset_reason::name()` (`molt/reset_reason.hpp`) is the ESP-IDF reset reason as
a short stable name.

The ring itself is plain C (`molt/logring.h`, no ESP-IDF, no heap) and is
tested on the host; `remote_log` is the thin ESP-IDF part that feeds it.
Serialising the result for a transport is the consumer's job.

## Development

Run the host checks, which need CMake, a C++17 compiler and the source of
ESP-IDF (for its cJSON, `esp_ota_ops.c` and NVS; `IDF_PATH` says where it is).
They run whole updates, with the power cut before and in the middle of every
single flash operation:

```sh
. /path/to/esp-idf/export.sh
tests/host/run.sh
```

`scripts/bootstrap-idf.sh` installs the ESP-IDF version of `.idf-version` into
`../.tools/` next to this checkout when you do not have it.

See [CONTRIBUTING.md](CONTRIBUTING.md), and [SECURITY.md](SECURITY.md) for what
Molt does and does not check about an image.

## License

Apache-2.0, see [LICENSE](LICENSE). The repository contains no third-party code;
ESP-IDF and its cJSON are used from your ESP-IDF installation.
