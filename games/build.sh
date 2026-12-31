#!/usr/bin/env bash
# Build SDL and SuperTuxKart, with the libraries they need.
# usage: build.sh <c-sdk> <distfiles> <c++-stage> <hyprland-sysroot> <work>
set -euo pipefail

games=$(cd -- "$(dirname -- "$0")" && pwd)
# common.sh takes the toolchain file from here.
port=$(realpath "$games/../hypr")
export SAEOS_SDK=$(realpath "$1")
distfiles=$(realpath -m "$2")
export SAEOS_CXX_STAGE=$(realpath "$3")
base=$(realpath "$4")
work=$(realpath -m "$5")
export SAEOS_SYSROOT=$work/sysroot
export SAEOS_CLANG=$(command -v "${SAEOS_CLANG:-clang}")
export SAEOS_CLANGXX=$(command -v "${SAEOS_CLANGXX:-clang++}")
mkdir -p "$distfiles" "$work/src"
exec 9>"$work/.lock"
flock 9
. "$port/common.sh"

github=https://github.com
fetch SDL2-2.32.10.tar.gz $github/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz
fetch libogg-1.3.6.tar.gz https://downloads.xiph.org/releases/ogg/libogg-1.3.6.tar.gz
fetch libvorbis-1.3.7.tar.gz https://downloads.xiph.org/releases/vorbis/libvorbis-1.3.7.tar.gz
fetch libjpeg-turbo-3.1.2.tar.gz $github/libjpeg-turbo/libjpeg-turbo/releases/download/3.1.2/libjpeg-turbo-3.1.2.tar.gz
fetch libsamplerate-0.2.2.tar.xz $github/libsndfile/libsamplerate/releases/download/0.2.2/libsamplerate-0.2.2.tar.xz
fetch curl-8.16.0.tar.gz https://curl.se/download/curl-8.16.0.tar.gz
fetch mbedtls-3.6.5.tar.bz2 $github/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.5/mbedtls-3.6.5.tar.bz2
# The release has the tracks, karts and textures as well (726 MB).
fetch SuperTuxKart-1.5-src.tar.gz $github/supertuxkart/stk-code/releases/download/1.5/SuperTuxKart-1.5-src.tar.gz
(cd "$distfiles" && sha256sum --quiet -c "$games/games.sha256")

key() {
    { "$SAEOS_CLANGXX" --version; hash_files "$@" "$port"/{common.sh,cross.cmake}; } |
        sha256sum | cut -d' ' -f1
}
fresh() {
    [[ -f $work/$1.ready && $(<"$work/$1.ready") == "$2" ]]
}

libraries=$({ key "$games/build.sh" "$games/games.sha256" "$SAEOS_SDK/include"; cat "$base/../ready"; } |
    sha256sum | cut -d' ' -f1)
if ! fresh libraries "$libraries"; then
    rm -rf -- "$work"/*.ready "$work/src" "$work/build" "$SAEOS_SYSROOT"
    mkdir -p "$work/src" "$work/build" "$SAEOS_SYSROOT/usr"
    cp -a "$base/usr/include" "$base/usr/lib" "$SAEOS_SYSROOT/usr/"
    # The zlib in there has no package file, which FreeType asks for.
    printf '%s\n' 'Name: zlib' 'Description: zlib' "Version: 1.3.1" 'Libs: -lz' > "$SAEOS_SYSROOT/usr/lib/pkgconfig/zlib.pc"

    # The tests of SDL are left out, and so is what needs a missing service:
    # D-Bus, udev, libdecor and direct access to the display.
    unpack SDL2 SDL2-2.32.10.tar.gz
    # Name windows after the program, which SDL reads from /proc.
    sed -i 's/defined(__LINUX__)/(defined(__LINUX__) || defined(__saeos__))/' \
        "$work/src/SDL2/src/video/wayland/SDL_waylandvideo.c"
    build SDL2 -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_X11=OFF -DSDL_KMSDRM=OFF -DSDL_VULKAN=OFF \
        -DSDL_WAYLAND=ON -DSDL_WAYLAND_{SHARED,LIBDECOR}=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=ON \
        -DSDL_OSS=ON -DSDL_{ALSA,PULSEAUDIO,PIPEWIRE,JACK,SNDIO}=OFF \
        -DSDL_{DBUS,IBUS,LIBUDEV,HIDAPI,RPATH}=OFF -DSDL_PTHREADS_SEM=OFF
    grep -q 'define SDL_AUDIO_DRIVER_OSS 1' "$SAEOS_SYSROOT/usr/include/SDL2/SDL_config.h"

    unpack libogg libogg-1.3.6.tar.gz
    build libogg -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF -DINSTALL_DOCS=OFF
    unpack libvorbis libvorbis-1.3.7.tar.gz
    build libvorbis -DBUILD_SHARED_LIBS=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    unpack libjpeg-turbo libjpeg-turbo-3.1.2.tar.gz
    build libjpeg-turbo -DENABLE_STATIC=OFF -DWITH_TURBOJPEG=OFF -DWITH_SIMD=OFF
    unpack libsamplerate libsamplerate-0.2.2.tar.xz
    build libsamplerate -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF -DLIBSAMPLERATE_EXAMPLES=OFF \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    unpack curl curl-8.16.0.tar.gz
    # SuperTuxKart is offline here, so HTTPS is not needed.
    build curl -DBUILD_SHARED_LIBS=ON -DBUILD_CURL_EXE=OFF -DHTTP_ONLY=ON -DENABLE_IPV6=OFF \
        -DCURL_ENABLE_SSL=OFF -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF -DUSE_LIBIDN2=OFF \
        -DUSE_NGHTTP2=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DBUILD_LIBCURL_DOCS=OFF \
        -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF
    unpack mbedtls mbedtls-3.6.5.tar.bz2
    build mbedtls -DUSE_SHARED_MBEDTLS_LIBRARY=ON -DUSE_STATIC_MBEDTLS_LIBRARY=OFF \
        -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DMBEDTLS_FATAL_WARNINGS=OFF \
        -DCMAKE_C_FLAGS="-D_POSIX_VERSION=199309L -DMBEDTLS_NO_UDBL_DIVISION"
    printf '%s\n' "$libraries" > "$work/libraries.ready"
fi

game=$({ echo "$libraries"; key "$games/supertuxkart.patch" "$games/include"; } | sha256sum | cut -d' ' -f1)
if ! fresh supertuxkart "$game"; then
    rm -rf -- "$work/src/supertuxkart" "$work/build/supertuxkart"
    unpack supertuxkart SuperTuxKart-1.5-src.tar.gz
    patch -d "$work/src/supertuxkart" -p1 < "$games/supertuxkart.patch"
    build supertuxkart -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DPTHREAD_LIBRARY=c \
        -DCMAKE_{C,CXX}_STANDARD_INCLUDE_DIRECTORIES="$games/include" \
        -DUSE_GLES2=ON -DNO_SHADERC=ON -DUSE_MOJOAL=ON -DUSE_DNS_C=ON -DBUILD_RECORDER=OFF \
        -DUSE_{WIIUSE,SQLITE3,CRYPTO_OPENSSL}=OFF -DUSE_SYSTEM_{ANGELSCRIPT,ENET,MCPP,SQUISH}=OFF
    printf '%s\n' "$game" > "$work/supertuxkart.ready"
fi
