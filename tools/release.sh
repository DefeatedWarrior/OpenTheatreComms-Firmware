#!/bin/sh
# Build the beltpack firmware for a release, and put the files a GitHub Release and the browser
# flasher (https://defeatedwarrior.github.io/flasher.html#beltpack) need into one folder:
#
#   opentheatrecomms-beltpack-<version>-full.bin  bootloader, partition table and app in one image,
#                                                 flashed at 0x0: a first install or a recovery.
#                                                 It wipes the pack's settings and pairing.
#   opentheatrecomms-beltpack-<version>-ota.bin   the app alone, for setup mode's Firmware update,
#                                                 which keeps the settings and pairing
#   flasher.json                                  the board list the flasher page shows
#
# Needs ESP-IDF v6.1 (. ~/esp/esp-idf-v6.1/export.sh). The release workflow runs it in
# Espressif's container (.github/workflows/release.yml).
#
# Usage: tools/release.sh <version> [out-dir, default dist]
set -eu

version=${1:?usage: tools/release.sh <version> [out-dir]}
case $version in
    [!0-9A-Za-z]* | *[!0-9A-Za-z._-]*)
        echo "version \"$version\": letters, digits, '.', '_' and '-' only" >&2
        exit 1
        ;;
esac
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "${2:-dist}"
out=$(cd "${2:-dist}" && pwd)
build="$root/build/release-beltpack"
name="opentheatrecomms-beltpack-$version"

# Its own build folder and sdkconfig, so a release never picks up a developer's local settings.
# The version is what the pack shows at power-on and under Info.
rm -rf "$build"
idf.py -C "$root/beltpack" -B "$build" -DSDKCONFIG="$build/sdkconfig" -DPROJECT_VER="$version" build

(cd "$build" && python -m esptool --chip esp32s3 merge-bin -o "$out/$name-full.bin" @flash_args)
cp "$build/beltpack.bin" "$out/$name-ota.bin"

python - "$out" "$version" "$name" <<'EOF'
import json, os, sys
out, version, name = sys.argv[1:4]
with open(os.path.join(out, "flasher.json"), "w") as f:
    json.dump({"version": version, "boards": [{
        "board": "beltpack",
        "chip_family": "ESP32-S3",
        "description": "OpenTheatreComms beltpack, main board v1: ESP32-S3 with 8 MB flash and 8 MB PSRAM",
        "full": name + "-full.bin",
        "ota": name + "-ota.bin",
    }]}, f, indent=2)
    f.write("\n")
EOF
ls -l "$out"
