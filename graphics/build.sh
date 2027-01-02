#!/usr/bin/env bash
# Run from the distribution root. Keep the desktop's headers-only DRM separate.
set -euo pipefail
port=$(realpath "$(dirname "$0")")
export SAEOS_SDK=$(realpath "$1")
dist=$(realpath -m "$2")
R=$(realpath -m "$3")
desktop=$(realpath "$4")/usr
export SAEOS_SYSROOT=$R/sysroot SAEOS_CXX_STAGE=$R/llvm/stage
p=$SAEOS_SYSROOT/usr
jobs=${SAEOS_GRAPHICS_JOBS:-8}
mkdir -p "$dist" "$R/src" "$p/include/sys" "$p/include/elfutils" "$p/lib/pkgconfig" "$p/share/pkgconfig"
exec 9>"$R/.lock"
flock 9
unpack() {
    local name=$1 url=$2 sha=$3 file=$dist/${2##*/}
    if [[ ! -f $file ]]; then
        curl -fLSs "$url" -o "$file.partial"
        printf '%s  %s\n' "$sha" "$file.partial" | sha256sum -c -
        mv "$file.partial" "$file"
    fi
    printf '%s  %s\n' "$sha" "$file" | sha256sum -c -
    local stamp
    stamp=$(sha256sum "$port/$name.patch" "$file" | sha256sum)
    if [[ $(cat "$R/src/$name/.stamp" 2>/dev/null || :) != "$stamp" ]]; then
        rm -rf "$R/src/$name" "$R/build-$name"
        mkdir -p "$R/src/$name"
        tar -xf "$file" --strip-components=1 -C "$R/src/$name"
        patch -d "$R/src/$name" -p1 <"$port/$name.patch"
        echo "$stamp" >"$R/src/$name/.stamp"
    fi
}
unpack libdrm https://dri.freedesktop.org/libdrm/libdrm-2.4.124.tar.xz ac36293f61ca4aafaf4b16a2a7afff312aa4f5c37c9fbd797de9e3c0863ca379
unpack elfutils https://sourceware.org/elfutils/ftp/0.192/elfutils-0.192.tar.bz2 616099beae24aba11f9b63d86ca6cc8d566d968b802391334c91df54eab416b4
unpack mesa https://archive.mesa3d.org/mesa-25.0.7.tar.xz 592272df3cf01e85e7db300c449df5061092574d099da275d19e97ef0510f8a6
cp -a "$desktop"/lib/lib{z,expat,ffi,wayland-client,wayland-server,wayland-egl}.* "$p/lib/"
cp -a "$desktop"/include/{zconf.h,zlib.h,expat*.h,ffi*.h,libintl.h,wayland-*.h} "$p/include/"
cp -a "$desktop"/lib/pkgconfig/{expat,libffi,wayland-client,wayland-server,wayland-egl,wayland-egl-backend}.pc "$p/lib/pkgconfig/"
cp -a "$desktop"/share/pkgconfig/wayland-protocols.pc "$p/share/pkgconfig/"
rm -rf "$p/share/wayland-protocols"
cp -a "$desktop"/share/wayland-protocols "$p/share/"
cp -a "$port/include/sys/ioccom.h" "$p/include/sys/"
cp -a "$port/include/byteswap.h" "$p/include/"
ws=$(command -v wayland-scanner)
sed "s|@SYSROOT@|$SAEOS_SYSROOT|g;s|@PORTS@|$(dirname "$port")|g;s|@WAYLAND_SCANNER@|$ws|g" "$port/cross.ini.in" >"$R/cross.ini"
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
build libdrm -Dauto_features=disabled -Damdgpu=enabled -Dtests=false -Dudev=true
(
    cd "$R/src/elfutils"
    cp -a "$port/include/elf-search.h" lib/
    export CC=$port/../wayland/saeos-meson-cc AR=llvm-ar RANLIB=llvm-ranlib
    # Only the command-line tools require argp, fts and obstack.
    ac_cv_search_argp_parse='none required' ac_cv_search_fts_close='none required' \
    ac_cv_search__obstack_free='none required' ./configure --host=x86_64-linux-gnu \
        --build=x86_64-pc-linux-gnu --disable-debuginfod --disable-libdebuginfod \
        --disable-nls --disable-werror --without-bzlib --without-lzma --without-zstd --prefix=/usr
    make -C lib eu-search.o
    make -C libelf -j"$jobs" libelf.a
    cp libelf/libelf.a "$p/lib/"
    llvm-ar rcs "$p/lib/libelf.a" lib/eu-search.o
    cp -a libelf/{gelf.h,libelf.h} "$p/include/"
    cp -a libelf/elf.h "$p/include/elfutils/"
)
h="-I$p/include/elfutils -include $port/include/mesa-compat.h"
build mesa -Dc_args="-O2 -D_GNU_SOURCE -D_DEFAULT_SOURCE $h" -Dcpp_args="$h" \
    -Dcpp_rtti=false -Dgallium-drivers=radeonsi,virgl -Dvulkan-drivers= -Dllvm=disabled \
    -Damdgpu-virtio=true -Dplatforms=wayland -Degl=enabled -Dgles2=enabled -Dgles1=disabled -Dgbm=enabled \
    -Dglx=disabled -Dshader-cache=disabled -Dglvnd=disabled -Dopengl=false \
    -Dlibunwind=disabled -Dvalgrind=disabled -Dzstd=disabled -Dxmlconfig=disabled \
    -Dvideo-codecs= -Dlmsensors=disabled -Dgallium-va=disabled -Dgallium-vdpau=disabled
