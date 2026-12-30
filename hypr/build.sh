#!/usr/bin/env bash
# Build hyprutils and Aquamarine with its SaeOS backend.
# usage: build.sh <c-sdk> <distfiles> <c++-stage> <graphics-sysroot> <work>
set -euo pipefail

port=$(cd -- "$(dirname -- "$0")" && pwd)
export SAEOS_SDK=$(realpath "$1")
distfiles=$(realpath -m "$2")
export SAEOS_CXX_STAGE=$(realpath "$3")
graphics=$(realpath "$4")
work=$(realpath -m "$5")
export SAEOS_SYSROOT=$work/sysroot
export SAEOS_CLANGXX=$(command -v "${SAEOS_CLANGXX:-clang++}")
hyprutils=0.14.5
aquamarine=0.16.0
mkdir -p "$distfiles" "$work/src"
exec 9>"$work/.lock"
flock 9

. "$port/common.sh"

fetch_tag hyprutils "$hyprutils" hyprwm/hyprutils "v$hyprutils"
fetch_tag aquamarine "$aquamarine" hyprwm/aquamarine "v$aquamarine"
(cd "$distfiles" && sha256sum --quiet -c "$port/distfiles.sha256")

key=$({ "$SAEOS_CLANGXX" --version; hash_files "$port/build.sh" "$port/common.sh" "$port/cross.cmake" \
    "$port/distfiles.sha256" "$port/aquamarine.patch" "$port/aquamarine" \
    "$SAEOS_SDK/include" "$SAEOS_SDK/lib" "$SAEOS_CXX_STAGE" "$graphics/usr/lib" \
    "$graphics/usr/include"; } | sha256sum | cut -d' ' -f1)
if [[ -f $work/ready && $(<"$work/ready") == "$key" ]]; then
    exit 0
fi
rm -rf -- "$work/ready" "$work/src" "$work/build" "$SAEOS_SYSROOT"
mkdir -p "$work/src" "$SAEOS_SYSROOT"
cp -a "$graphics/usr" "$SAEOS_SYSROOT/"

unpack hyprutils "hyprutils-$hyprutils.tar.gz"
build hyprutils

unpack aquamarine "aquamarine-$aquamarine.tar.gz"
patch -d "$work/src/aquamarine" -p1 < "$port/aquamarine.patch"
cp -r "$port/aquamarine/." "$work/src/aquamarine/"
build aquamarine -DAQ_LINUX_BACKENDS=OFF -DAQ_SAEOS_BACKEND=ON

library=$SAEOS_SYSROOT/usr/lib/libaquamarine.so
if "${SAEOS_READELF:-readelf}" -d "$library" | grep -E 'NEEDED.*(input|seat|udev|display-info|wayland)'; then
    echo 'libaquamarine needs a Linux session library' >&2
    exit 1
fi
printf '%s\n' "$key" > "$work/ready"
