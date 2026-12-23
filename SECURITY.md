# Security policy

## Reporting a vulnerability

Please do not open a public issue for a security problem. On GitHub use
**Security > Report a vulnerability** of this repository, or open an issue that
only asks for a private channel. Say what you found, how to reproduce it, which
commit you used and the impact you expect.

## What Molt checks

- `pull_from_url` and `check_http_manifest` accept only `https://` URLs, follow
  only redirects to such URLs, and verify the server with ESP-IDF's certificate
  bundle.
- Credential headers are removed when a redirect leaves the original host.
- Before the slot is erased, the image must have a valid header for this chip
  and, where the caller asks for it, for this project. ESP-IDF validates the
  complete image before it can be booted.
- With rollback enabled, an image that is never confirmed is replaced by the
  previous one.

## What Molt does not check

- **Who made the image.** Molt does not verify a signature. Whoever controls the
  update server, or the sender of a pushed update, controls the device. Use
  ESP-IDF's secure boot or signed app images when that matters.
- **The sender of a pushed update.** `molt::ota::PushUpdate` trusts its caller, so the
  transport in front of it must authenticate the sender.
- **What the log contains.** `remote_log` returns whatever the device printed.
  Do not log secrets, and protect the way it is read.

## Supported versions

There is no release yet. Fixes go to the main branch.
