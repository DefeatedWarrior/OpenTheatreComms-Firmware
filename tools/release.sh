#!/bin/sh
# Build the firmware for a release, and put the files a GitHub Release and the browser flasher
# (https://defeatedwarrior.github.io/flasher.html#beltpack) need into one folder:
#
#   opentheatrecomms-beltpack-<version>-full.bin        bootloader, partition table and app in one
#                                                       image, flashed at 0x0: a first install or a
#                                                       recovery. It wipes the pack's settings and
#                                                       pairing.
#   opentheatrecomms-beltpack-<version>-ota.bin         the app alone, for setup mode's Firmware
#                                                       update, which keeps the settings and pairing
#   opentheatrecomms-beltpack-test-<version>-full.bin   the beltpack hardware test (bringup/beltpack_test)
#   opentheatrecomms-base-test-<version>-full.bin       the base station hardware test
#                                                       (bringup/base_test), ESP32-P4 revision 3.1 on
#   opentheatrecomms-base-test-rev1-<version>-full.bin  the same for ESP32-P4 revisions 0.x and 1.x
#   flasher.json                                        the list of images the flasher page shows
#
# Every image is a full one, flashed at 0x0. Needs ESP-IDF v6.1 (. ~/esp/esp-idf-v6.1/export.sh).
# The release workflow runs it in Espressif's container (.github/workflows/release.yml).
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

# build <image name> <project folder> <target> [extra sdkconfig defaults file]
#
# Each image gets its own build folder and sdkconfig, so a release never picks up a developer's
# local settings. The target goes on the command line and in the environment, so the container's
# IDF_TARGET can't disagree with it. The version is what the app shows at start-up.
build() {
    name=$1
    project=$root/$2
    target=$3
    dir=$root/build/release-$name
    defaults=$project/sdkconfig.defaults
    if [ -n "${4:-}" ]; then
        defaults="$defaults;$project/$4"
    fi
    rm -rf "$dir"
    IDF_TARGET=$target idf.py -C "$project" -B "$dir" -DIDF_TARGET="$target" -DSDKCONFIG="$dir/sdkconfig" \
        -DSDKCONFIG_DEFAULTS="$defaults" -DPROJECT_VER="$version" build
    (cd "$dir" && python -m esptool --chip "$target" merge-bin \
        -o "$out/opentheatrecomms-$name-$version-full.bin" @flash_args)
}

build beltpack beltpack esp32s3
cp "$root/build/release-beltpack/beltpack.bin" "$out/opentheatrecomms-beltpack-$version-ota.bin"
build beltpack-test bringup/beltpack_test esp32s3
build base-test bringup/base_test esp32p4
build base-test-rev1 bringup/base_test esp32p4 sdkconfig.defaults.rev1

python - "$out" "$version" <<'EOF'
import json, os, sys
out, version = sys.argv[1:3]

def full(name):
    return "opentheatrecomms-%s-%s-full.bin" % (name, version)

boards = [
    {"board": "beltpack", "chip_family": "ESP32-S3", "name": "OpenTheatreComms beltpack firmware",
     "description": "OpenTheatreComms beltpack, main board v1: ESP32-S3 with 8 MB flash and 8 MB PSRAM",
     "full": full("beltpack"), "ota": "opentheatrecomms-beltpack-%s-ota.bin" % version},
    {"board": "beltpack-test", "chip_family": "ESP32-S3", "name": "OpenTheatreComms beltpack hardware test",
     "description": "Hardware test for a beltpack (main board v1 with its top board): checks each part "
                    "from a serial console. It replaces the beltpack firmware until that is installed again.",
     "full": full("beltpack-test")},
    {"board": "base-test", "chip_family": "ESP32-P4", "name": "OpenTheatreComms base station hardware test",
     "description": "Hardware test for a base station: the ESP32-P4-NANO on its carrier board, "
                    "for an ESP32-P4 of revision 3.1 or later.",
     "full": full("base-test")},
    {"board": "base-test-rev1", "chip_family": "ESP32-P4",
     "name": "OpenTheatreComms base station hardware test (ESP32-P4 revision 0.x or 1.x)",
     "description": "Hardware test for a base station whose ESP32-P4 is revision 0.x or 1.x (older NANOs).",
     "full": full("base-test-rev1")},
]
with open(os.path.join(out, "flasher.json"), "w") as f:
    json.dump({"version": version, "boards": boards}, f, indent=2)
    f.write("\n")
EOF
ls -l "$out"
