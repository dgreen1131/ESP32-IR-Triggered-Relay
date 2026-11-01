#!/usr/bin/env bash
# Copies the built firmware for every board into ./site and writes the manifest.
# Run after "pio run". Usage: tools/assemble_site.sh <version>
#
#   PlatformIO env   ->  site folder         (must match web/manifest.json)
#   esp32dev         ->  firmware/esp32
#   esp32s3          ->  firmware/esp32s3
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="${1:-dev}"

rm -rf site
mkdir -p site
cp web/index.html site/

BOOT_APP0=$(find "$HOME/.platformio/packages" -name boot_app0.bin | head -n 1)
if [ -z "$BOOT_APP0" ]; then echo "boot_app0.bin not found" >&2; exit 1; fi

for pair in esp32dev:esp32 esp32s3:esp32s3; do
  env="${pair%%:*}"; dir="site/firmware/${pair##*:}"
  mkdir -p "$dir"
  cp ".pio/build/$env/bootloader.bin" \
     ".pio/build/$env/partitions.bin" \
     ".pio/build/$env/firmware.bin" "$dir/"
  cp "$BOOT_APP0" "$dir/boot_app0.bin"
done

sed "s/__VERSION__/$VERSION/" web/manifest.json > site/manifest.json
echo "Site ready in ./site (version $VERSION)"
