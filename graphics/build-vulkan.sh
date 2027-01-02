#!/usr/bin/env bash
# Build against the existing Polaris graphics sysroot in an isolated directory.
set -euo pipefail
port=$(realpath "$(dirname "$0")")
export SAEOS_SDK=$(realpath "$1")
dist=$(realpath "$2")
gfx=$(realpath "$3")
R=$(realpath -m "$4")
export SAEOS_SYSROOT=$R/sysroot SAEOS_CXX_STAGE=$gfx/llvm/stage
p=$SAEOS_SYSROOT/usr
jobs=${SAEOS_GRAPHICS_JOBS:-8}
mkdir -p "$R/src" "$SAEOS_SYSROOT"
exec 9>"$R/.lock"
flock 9
cp -a "$gfx/sysroot/." "$SAEOS_SYSROOT/"
sed "s|$gfx/sysroot|$SAEOS_SYSROOT|g" "$gfx/cross.ini" >"$R/cross.ini"
fetch() {
    local name=$1 repo=$2 version=$3 hash=$4 archive=$dist/$1-$3.tar.gz
    if [[ ! -f $archive ]]; then
        curl -fLSs --retry 2 "https://codeload.github.com/$repo/tar.gz/refs/tags/$version" -o "$archive.partial"
        printf '%s  %s\n' "$hash" "$archive.partial" | sha256sum -c -
        mv "$archive.partial" "$archive"
    fi
    printf '%s  %s\n' "$hash" "$archive" | sha256sum -c -
    mkdir -p "$R/$name"
    tar xf "$archive" --strip-components=1 -C "$R/$name"
    if [[ -f "$port/$name.patch" ]]; then
        patch -d "$R/$name" -p1 <"$port/$name.patch"
    fi
}
fetch Vulkan-Headers KhronosGroup/Vulkan-Headers v1.4.304 5e1a06b3f27e7581b55d1dea176fd97ee0a2f299406db2f437c1d2f297ceba5b
fetch Vulkan-Loader KhronosGroup/Vulkan-Loader v1.4.304 368d8281604a3f4dee038bfcc55c44e305031ec67f6e3fdd50cdeb83586c99f9
fetch Vulkan-Tools KhronosGroup/Vulkan-Tools v1.4.304 fa17870f531affec06dfd5cab8121cb6e54777f779dab59fccafeb136fe43e19
fetch volk zeux/volk vulkan-sdk-1.4.304.0 2a563c9dd926c804d91d7b84c59516678ccb32d039038049fc20eb22547c88fb
stamp=$(cat "$gfx/src/mesa/.stamp" "$port"/{radv,venus}.patch | sha256sum)
if [[ $(cat "$R/src/mesa/.vulkan-stamp" 2>/dev/null || :) != "$stamp" ]]; then
    rm -rf "$R/src/mesa"
    cp -a "$gfx/src/mesa" "$R/src/"
    patch -d "$R/src/mesa" -p1 <"$port/radv.patch"
    patch -d "$R/src/mesa" -p1 <"$port/venus.patch"
    echo "$stamp" >"$R/src/mesa/.vulkan-stamp"
fi
build() {
    local name=$1
    shift
    local setup=()
    if [[ -f "$R/build-$name/build.ninja" ]]; then
        setup+=(--reconfigure)
    fi
    meson setup "${setup[@]}" "$R/build-$name" "$R/src/$name" --cross-file "$R/cross.ini" \
        --prefix=/usr --libdir=lib --wrap-mode=nofallback -Dbuildtype=release "$@"
    ninja -C "$R/build-$name" -j"$jobs"
    DESTDIR=$SAEOS_SYSROOT meson install -C "$R/build-$name" --no-rebuild
}
h="-I$p/include/elfutils -include $port/include/mesa-compat.h"
build mesa -Dc_args="-O2 -D_GNU_SOURCE -D_DEFAULT_SOURCE $h" -Dcpp_args="$h" \
    -Dcpp_rtti=false -Dgallium-drivers=radeonsi -Dvulkan-drivers=amd,virtio -Dllvm=disabled \
    -Damdgpu-virtio=true -Dplatforms=wayland -Degl=enabled -Dgles2=enabled -Dgles1=disabled -Dgbm=enabled \
    -Dglx=disabled -Dshader-cache=disabled -Dglvnd=disabled -Dopengl=false \
    -Dlibunwind=disabled -Dvalgrind=disabled -Dzstd=disabled -Dxmlconfig=disabled \
    -Dvideo-codecs= -Dlmsensors=disabled -Dgallium-va=disabled -Dgallium-vdpau=disabled
export PKG_CONFIG_LIBDIR="$p/lib/pkgconfig:$p/share/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$SAEOS_SYSROOT"
cmake -G Ninja -S "$R/Vulkan-Headers" -B "$R/bh" \
    -DCMAKE_INSTALL_PREFIX=/usr -DVULKAN_HEADERS_ENABLE_TESTS=OFF
DESTDIR="$SAEOS_SYSROOT" cmake --install "$R/bh"
cmake -G Ninja -S "$R/Vulkan-Loader" -B "$R/bl" \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
    -DCMAKE_C_COMPILER="$port/../wayland/saeos-meson-cc" \
    -DCMAKE_CXX_COMPILER="$port/saeos-meson-cxx" \
    -DCMAKE_PREFIX_PATH="$p" -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_WSI_WAYLAND_SUPPORT=ON \
    -DBUILD_WSI_XCB_SUPPORT=OFF -DBUILD_WSI_XLIB_SUPPORT=OFF \
    -DBUILD_TESTS=OFF -DBUILD_WERROR=OFF
ninja -C "$R/bl" -j"$jobs"
DESTDIR="$SAEOS_SYSROOT" cmake --install "$R/bl"
c="$R/Vulkan-Tools/cube"
proto="$p/share/wayland-protocols"
shell="$proto/stable/xdg-shell/xdg-shell.xml"
deco="$proto/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
wayland-scanner client-header "$shell" "$R/xdg-shell-client-header.h"
wayland-scanner client-header "$deco" "$R/xdg-decoration-client-header.h"
mkdir -p "$R/linux"
cp "$5/sysroot/usr/include/linux/input-event-codes.h" "$R/linux/"
wayland-scanner private-code "$shell" "$R/xdg.c"
wayland-scanner private-code "$deco" "$R/deco.c"
flags=(-O2 -DVK_USE_PLATFORM_WAYLAND_KHR -I"$R" -I"$R/volk")
"$port/../wayland/saeos-meson-cc" "${flags[@]}" "$c/cube.c" "$R/xdg.c" "$R/deco.c" \
    -lwayland-client -lm -o "$R/vkcube"
d="$R/Vulkan-Tools/vulkaninfo"
"$port/saeos-meson-cxx" -O2 -DVK_NO_PROTOTYPES -std=c++17 -I"$R/volk" -I"$d" -I"$d/generated" \
    "$d/vulkaninfo.cpp" -o "$R/vulkaninfo"
