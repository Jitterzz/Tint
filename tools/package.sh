#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Tint: put the files of a release into dist/.
#
#   tools/package.sh OWNER/REPOSITORY
#
# payload.json and icons.json are for Payload Manager: people can add the
# address of payload.json as a source there, to install and update Tint.
set -euo pipefail
cd "$(dirname "$0")/.."

repo=${1:?usage: tools/package.sh OWNER/REPOSITORY}
home="https://github.com/$repo"
version=$(sed -n 's/^#define TINT_VERSION "\(.*\)"$/\1/p' src/util.h)
notes=$(awk -v v="## $version" '$0 == v {on = 1; next} /^## / {on = 0} on' CHANGELOG.md)

[ -n "$version" ] || { echo "no version in src/util.h" >&2; exit 1; }
[ -n "$notes" ] || { echo "CHANGELOG.md has nothing about $version" >&2; exit 1; }
[ -s tint.elf ] || { echo "build tint.elf first" >&2; exit 1; }

rm -rf dist
mkdir -p build dist
cp tint.elf dist/
(cd dist && sha256sum tint.elf > SHA256SUMS)
printf '%s\n' "$version" > build/version
printf '%s\n' "$notes" > build/notes.md

jq -n --arg icon "data:image/svg+xml;base64,$(base64 -w0 assets/icon.svg)" \
  '{icons: {tint: $icon}}' > dist/icons.json

jq -n --arg home "$home" --arg repo "$repo" --arg version "$version" \
  --arg date "$(date -u +%F)" --arg sum "$(cut -d' ' -f1 dist/SHA256SUMS)" \
  '{
    name: "Tint",
    icons_url: "\($home)/releases/latest/download/icons.json",
    payloads: [{
      id: "tint",
      name: "Tint",
      filename: "tint.elf",
      url: "\($home)/releases/download/v\($version)/tint.elf",
      description: "Change the light color of your controller, on the home screen and in games. Firmware 1.00 to 14.42. Opens a page on port 8855.",
      version: "v\($version)",
      last_update: $date,
      category: "Utilities & Tools",
      checksum: $sum,
      author: ($repo | split("/")[0]),
      icon_key: "tint",
      source: "\($home)/releases",
      details_url: "https://raw.githubusercontent.com/\($repo)/main/README.md"
    }]
  }' > dist/payload.json

ls -l dist
