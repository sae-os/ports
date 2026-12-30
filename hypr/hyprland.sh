#!/usr/bin/env bash
# Build Hyprland, the libraries it needs, and grim.
# usage: hyprland.sh <c-sdk> <distfiles> <c++-stage> <aquamarine-work> <work>
set -euo pipefail

port=$(cd -- "$(dirname -- "$0")" && pwd)
export SAEOS_SDK=$(realpath "$1")
distfiles=$(realpath -m "$2")
export SAEOS_CXX_STAGE=$(realpath "$3")
aquamarine=$(realpath "$4")
work=$(realpath -m "$5")
export SAEOS_SYSROOT=$work/sysroot
export SAEOS_CLANG=$(command -v "${SAEOS_CLANG:-clang}")
export SAEOS_CLANGXX=$(command -v "${SAEOS_CLANGXX:-clang++}")
mkdir -p "$distfiles" "$work/src"
exec 9>"$work/.lock"
flock 9
. "$port/common.sh"

freedesktop=https://gitlab.freedesktop.org
fetch wayland-1.23.1.tar.xz $freedesktop/wayland/wayland/-/releases/1.23.1/downloads/wayland-1.23.1.tar.xz
fetch wayland-protocols-1.49.tar.xz $freedesktop/wayland/wayland-protocols/-/releases/1.49/downloads/wayland-protocols-1.49.tar.xz
fetch grim-1.5.0.tar.gz $freedesktop/emersion/grim/-/releases/v1.5.0/downloads/grim-1.5.0.tar.gz
fetch lua-5.5.1.tar.gz https://www.lua.org/ftp/lua-5.5.1.tar.gz
fetch libzip-1.11.4.tar.xz https://libzip.org/download/libzip-1.11.4.tar.xz
fetch_tag pugixml 1.15 zeux/pugixml v1.15
fetch_tag glaze 7.2.0 stephenberry/glaze v7.2.0
fetch_tag re2 2023-03-01 google/re2 2023-03-01
fetch_tag muparser 2.3.5 beltoforion/muparser v2.3.5
fetch_tag Little-CMS 2.17 mm2/Little-CMS lcms2.17
fetch_tag glslang 16.0.0 KhronosGroup/glslang 16.0.0
fetch_tag tomlplusplus 3.4.0 marzer/tomlplusplus v3.4.0
fetch_tag hyprwayland-scanner 0.4.6 hyprwm/hyprwayland-scanner v0.4.6
fetch_tag hyprland-protocols 0.8.0 hyprwm/hyprland-protocols v0.8.0
fetch_tag hyprlang 0.6.8 hyprwm/hyprlang v0.6.8
fetch_tag hyprgraphics 0.8.0 hyprwm/hyprgraphics v0.8.0
fetch_tag hyprcursor 0.1.14 hyprwm/hyprcursor v0.1.14
# The release archive contains the submodules.
fetch hyprland-0.57.2.tar.gz https://github.com/hyprwm/Hyprland/releases/download/v0.57.2/source-v0.57.2.tar.gz
(cd "$distfiles" && sha256sum --quiet -c "$port/hyprland.sha256")

key=$({ "$SAEOS_CLANGXX" --version; hash_files "$port/hyprland.sh" "$port/common.sh" \
    "$port/cross.cmake" "$port/hyprland.sha256" "$port"/hypr{land,graphics,cursor}.patch "$port/hyprland.lua" \
    "$port/../wayland/"{meson-cross.sh,saeos-meson-cc}; cat "$aquamarine/ready"; } |
    sha256sum | cut -d' ' -f1)
if [[ -f $work/ready && $(<"$work/ready") == "$key" ]]; then
    exit 0
fi
rm -rf -- "$work/ready" "$work/src" "$work/build" "$work/host" "$SAEOS_SYSROOT"
mkdir -p "$work/src" "$work/build" "$work/host" "$SAEOS_SYSROOT"
cp -a "$aquamarine/sysroot/usr" "$SAEOS_SYSROOT/"
usr=$SAEOS_SYSROOT/usr

pkg_config() {
    printf 'prefix=/usr\nName: %s\nDescription: %s\nVersion: %s\n%s\n' "$1" "$1" "$2" "$3" \
        > "$usr/lib/pkgconfig/$1.pc"
}
library() {
    local name=$1 archive=$2
    shift 2
    unpack "$name" "$archive"
    [[ ! -f $port/$name.patch ]] || patch -d "$work/src/$name" -p1 < "$port/$name.patch"
    build "$name" -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF "$@"
}
meson_port() {
    local name=$1 archive=$2
    shift 2
    unpack "$name" "$archive"
    meson setup "$work/build/$name" "$work/src/$name" --prefix=/usr --libdir=lib \
        --buildtype=release "$@"
    DESTDIR=$SAEOS_SYSROOT meson install -C "$work/build/$name"
    licenses "$name"
}

# Tools and protocols. The scanner runs on the host.
unpack pugixml pugixml-1.15.tar.gz
unpack hyprwayland-scanner hyprwayland-scanner-0.4.6.tar.gz
"${CXX:-c++}" -std=c++23 -O2 -DSCANNER_VERSION='"0.4.6"' -I "$work/src/pugixml/src" \
    "$work"/src/hyprwayland-scanner/src/*.cpp "$work/src/pugixml/src/pugixml.cpp" \
    -o "$work/host/hyprwayland-scanner"
export PATH=$work/host:$PATH
unpack wayland wayland-1.23.1.tar.xz
install -Dm644 "$work/src/wayland/protocol/wayland.xml" "$usr/share/wayland/wayland.xml"
pkg_config wayland-scanner 1.23.1 'pkgdatadir=${prefix}/share/wayland'
rm -rf -- "$usr/share/wayland-protocols"
meson_port wayland-protocols wayland-protocols-1.49.tar.xz -Dtests=false
library hyprland-protocols hyprland-protocols-0.8.0.tar.gz

unpack lua lua-5.5.1.tar.gz
lua=$work/src/lua/src
(
    cd "$lua"
    sources=()
    for source in *.c; do
        [[ $source == lua.c || $source == luac.c ]] || sources+=("$source")
    done
    "$SAEOS_SDK/saeos-cc" -O2 -fPIC -DLUA_USE_POSIX -DLUA_USE_DLOPEN -shared \
        -Wl,-soname,liblua.so.5.5 "${sources[@]}" -lm -ldl -o "$usr/lib/liblua.so.5.5"
)
ln -s liblua.so.5.5 "$usr/lib/liblua.so"
install -Dm644 -t "$usr/include/lua5.5" "$lua"/{lua.h,luaconf.h,lualib.h,lauxlib.h,lua.hpp}
pkg_config lua5.5 5.5.1 $'Libs: -L${prefix}/lib -llua\nCflags: -I${prefix}/include/lua5.5'
# The license is at the end of lua.h.
mkdir -p "$usr/share/licenses/lua"
sed -n '/^\* Copyright (C)/,/^\*\*\*/p' "$lua/lua.h" > "$usr/share/licenses/lua/LICENSE"
grep -q 'Permission is hereby granted' "$usr/share/licenses/lua/LICENSE"

"$port/../wayland/meson-cross.sh" "$SAEOS_SDK" "$SAEOS_SYSROOT" "$work/cross.ini"
meson_port lcms2 Little-CMS-2.17.tar.gz --cross-file "$work/cross.ini" \
    -Dauto_features=disabled -Dutils=false
library glaze glaze-7.2.0.tar.gz -Dglaze_DEVELOPER_MODE=OFF
library re2 re2-2023-03-01.tar.gz -DRE2_BUILD_TESTING=OFF
library muparser muparser-2.3.5.tar.gz -DENABLE_SAMPLES=OFF -DENABLE_OPENMP=OFF
library glslang glslang-16.0.0.tar.gz -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF \
    -DENABLE_GLSLANG_BINARIES=OFF -DENABLE_HLSL=OFF
library tomlplusplus tomlplusplus-3.4.0.tar.gz
pkg_config tomlplusplus 3.4.0 'Cflags: -I${prefix}/include'
library libzip libzip-1.11.4.tar.xz -DENABLE_{COMMONCRYPTO,GNUTLS,MBEDTLS,OPENSSL,WINDOWS_CRYPTO}=OFF \
    -DENABLE_{BZIP2,LZMA,ZSTD}=OFF -DBUILD_{TOOLS,REGRESS,OSSFUZZ,EXAMPLES,DOC}=OFF

library hyprlang hyprlang-0.6.8.tar.gz
library hyprgraphics hyprgraphics-0.8.0.tar.gz -DOPENGL_INCLUDE_DIR="$usr/include"
library hyprcursor hyprcursor-0.1.14.tar.gz
# Safe mode uses the example config, and SaeOS does not have its programs.
unpack hyprland hyprland-0.57.2.tar.gz
cp "$port/hyprland.lua" "$work/src/hyprland/example/hyprland.lua"
patch -d "$work/src/hyprland" -p1 < "$port/hyprland.patch"
# Hyprland's precompiled header does not work with scanning for modules.
build hyprland -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF -DOPENGL_INCLUDE_DIR="$usr/include" \
    -DCMAKE_CXX_SCAN_FOR_MODULES=OFF -DNO_XWAYLAND=ON -DNO_SYSTEMD=ON -DNO_HYPRPM=ON
install -Dm644 "$work/src/hyprland/subprojects/udis86/LICENSE" "$usr/share/licenses/udis86/LICENSE"
meson_port grim grim-1.5.0.tar.gz --cross-file "$work/cross.ini" \
    -Djpeg=disabled -Dman-pages=disabled -Dwerror=false

printf '%s\n' "$key" > "$work/ready"
