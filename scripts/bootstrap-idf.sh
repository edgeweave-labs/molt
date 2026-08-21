#!/bin/sh
# Install the ESP-IDF version this repository declares, into a sibling .tools
# directory, and print how to activate it.
#
# Versioned path on purpose: an unversioned "esp-idf" symlink is how two
# projects end up silently sharing a toolchain neither of them pinned.
set -eu

molt_root="$(cd "$(dirname "$0")/.." && pwd)"
idf_version="$(cat "$molt_root/.idf-version")"
idf_path="$molt_root/.tools/esp-idf-$idf_version"

if [ -d "$idf_path" ]; then
    printf 'ESP-IDF %s already present at %s\n' "$idf_version" "$idf_path"
else
    mkdir -p "$molt_root/.tools"
    git clone --depth 1 --branch "$idf_version" --recursive \
        https://github.com/espressif/esp-idf.git "$idf_path"
    "$idf_path/install.sh" esp32s3
fi

printf '\nActivate with:\n  . %s/export.sh\n' "$idf_path"
