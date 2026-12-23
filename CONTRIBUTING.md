# Contributing to Molt

Bug reports, questions and pull requests are welcome.

## Before you open a pull request

- `tests/host/run.sh` must pass, and `examples/component-smoke` must build with
  the ESP-IDF version in `.idf-version`. CI runs both.
- A new decision (may this image be written, may it stay) is a pure function
  with host tests. Code that calls ESP-IDF is tested on the host too, in
  `device_tests`: a flash in RAM under ESP-IDF's own `esp_ota_ops.c`.
- Say in the pull request which board you tried the change on, or that you did
  not have one.
- Write code comments, documents and commit messages in English.

## Rules

- **Generic.** No product, board, server or user interface in the code. What a
  device decides is a function argument or a hook, never a Kconfig option.
- **Judge before erasing.** A wrong or oversized image is refused before the
  slot is touched.
- **The `factory` partition is never written.**
- **Credentials do not follow a redirect** to another host. A change of
  `molt::ota::same_authority` updates `tests/host/same-authority-table.md` and its tests.

By contributing you agree that your contribution is licensed under Apache-2.0.
