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

fetch() {
    local name=$1-$2.tar.gz temporary
    [[ ! -f $distfiles/$name ]] || return 0
    temporary=$(mktemp "$distfiles/$name.XXXXXX")
    curl -4 --connect-timeout 20 --fail --show-error --silent --location \
        "https://github.com/hyprwm/$1/archive/refs/tags/v$2.tar.gz" --output "$temporary"
    mv -- "$temporary" "$distfiles/$name"
}
fetch hyprutils "$hyprutils"
fetch aquamarine "$aquamarine"
(cd "$distfiles" && sha256sum --quiet -c "$port/distfiles.sha256")

hash_files() {
    find "$@" -type f -print0 | sort -z | xargs -0 sha256sum
}
key=$({ "$SAEOS_CLANGXX" --version; hash_files "$port/build.sh" "$port/cross.cmake" \
    "$port/distfiles.sha256" "$port/aquamarine.patch" "$port/aquamarine" \
    "$SAEOS_SDK/include" "$SAEOS_SDK/lib" "$SAEOS_CXX_STAGE" "$graphics/usr/lib" \
    "$graphics/usr/include"; } | sha256sum | cut -d' ' -f1)
if [[ -f $work/ready && $(<"$work/ready") == "$key" ]]; then
    exit 0
fi
rm -rf -- "$work/ready" "$work/src" "$work/build" "$SAEOS_SYSROOT"
mkdir -p "$work/src" "$SAEOS_SYSROOT"
cp -a "$graphics/usr" "$SAEOS_SYSROOT/"

unpack() {
    mkdir "$work/src/$1"
    tar -xzf "$distfiles/$1-$2.tar.gz" --strip-components=1 -C "$work/src/$1"
}
build() {
    local name=$1
    shift
    cmake -S "$work/src/$name" -B "$work/build/$name" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$port/cross.cmake" -DCMAKE_INSTALL_PREFIX=/usr \
        -DCMAKE_INSTALL_LIBDIR=lib "$@"
    cmake --build "$work/build/$name"
    DESTDIR=$SAEOS_SYSROOT cmake --install "$work/build/$name"
    install -Dm644 "$work/src/$name/LICENSE" "$SAEOS_SYSROOT/usr/share/licenses/$name/LICENSE"
}

unpack hyprutils "$hyprutils"
build hyprutils

unpack aquamarine "$aquamarine"
patch -d "$work/src/aquamarine" -p1 < "$port/aquamarine.patch"
cp -r "$port/aquamarine/." "$work/src/aquamarine/"
build aquamarine -DAQ_LINUX_BACKENDS=OFF -DAQ_SAEOS_BACKEND=ON

library=$SAEOS_SYSROOT/usr/lib/libaquamarine.so
if "${SAEOS_READELF:-readelf}" -d "$library" | grep -E 'NEEDED.*(input|seat|udev|display-info|wayland)'; then
    echo 'libaquamarine needs a Linux session library' >&2
    exit 1
fi
printf '%s\n' "$key" > "$work/ready"
