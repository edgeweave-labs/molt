#!/usr/bin/env bash
# Install the ESP-IDF version this repository declares, into the workspace's
# shared .tools directory, and print how to activate it.
#
# Versioned path on purpose: an unversioned "esp-idf" symlink is how two
# projects end up silently sharing a toolchain neither of them pinned.
set -euo pipefail

molt_root="$(cd "$(dirname "$0")/.." && pwd)"
version_file="$molt_root/.idf-version"

if [[ ! -f "$version_file" ]]; then
  printf 'error: missing %s\n' "$version_file" >&2
  exit 1
fi
idf_version="$(cat "$version_file")"
if [[ ! "$idf_version" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] ||
   [[ "$(wc -l < "$version_file" | tr -d ' ')" != 1 ]]; then
  printf 'error: %s must contain one vMAJOR.MINOR.PATCH line\n' "$version_file" >&2
  exit 1
fi

# Resolve the workspace via --git-common-dir, not by walking up the tree: a
# linked worktree and the main checkout must land on the same toolchain, and
# walking up would pick a repo-local checkout in one context and the
# workspace one in another.
common_dir="$(git -C "$molt_root" rev-parse --git-common-dir)"
if [[ "$common_dir" != /* ]]; then
  common_dir="$molt_root/$common_dir"
fi
main_checkout_dir="$(cd "$common_dir/.." && pwd)"
workspace_dir="$(cd "$main_checkout_dir/.." && pwd)"
idf_path="$workspace_dir/.tools/esp-idf-$idf_version"

legacy_link="$molt_root/.tools/esp-idf"
if [[ -L "$legacy_link" ]]; then
  printf 'error: remove legacy symlink %s -> %s\n' \
    "$legacy_link" "$(readlink "$legacy_link")" >&2
  exit 1
fi

if [[ -d "$idf_path/.git" ]]; then
    printf 'ESP-IDF %s already present at %s\n' "$idf_version" "$idf_path"
else
    mkdir -p "$workspace_dir/.tools"
    git clone --depth 1 --branch "$idf_version" --recurse-submodules \
        --shallow-submodules https://github.com/espressif/esp-idf.git "$idf_path"
    "$idf_path/install.sh" esp32s3
fi

actual_version="$(git -C "$idf_path" describe --tags --exact-match 2>/dev/null || true)"
if [[ "$actual_version" != "$idf_version" ]]; then
  printf 'error: %s is %s, expected %s\n' \
    "$idf_path" "${actual_version:-not an exact tag}" "$idf_version" >&2
  exit 1
fi

printf '\nActivate with:\n  . %s/export.sh\n' "$idf_path"
