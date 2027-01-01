#!/usr/bin/env bash
# Build the demo and the tests, and write a manifest for their image.
# usage: build.sh <c-sdk> <c++-stage> <hypr-work> <out>
set -euo pipefail
port=$(cd -- "$(dirname -- "$0")/.." && pwd)
export SAEOS_SDK=$(realpath "$1")
stage=$(realpath "$2")
work=$(realpath "$3")
out=$(realpath -m "$4")
usr=$work/sysroot/usr
mkdir -p "$out/lib/gbm"

entry() {
    printf '[[file]]\nsource = "%s"\ntarget = "%s"\nmode = 0o755\n\n' "$(realpath "$1")" "$2"
}
cxx() {
    "$stage/saeos-c++" -std=c++26 -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
        -Wno-missing-designated-field-initializers -Wno-unused-value \
        -isystem "$usr/include" -isystem "$usr/include/pixman-1" -isystem "$usr/include/libdrm" \
        -L"$usr/lib" -Wl,-rpath-link,"$usr/lib" "$@"
}
cxx "$port/demo/aq-demo.cpp" -laquamarine -lhyprutils -lEGL -lGLESv2 -lgbm -o "$out/aq-demo"
cxx "$port/test/run.cpp" -o "$out/run"
"$SAEOS_SDK/saeos-cc" -shared -fPIC -O2 -Wall -Wextra -Werror -fno-delete-null-pointer-checks \
    "$port/test/crash.c" -o "$out/crash.so"
{
    entry "$SAEOS_SDK/lib/ld-saeos-x86_64.so.1" /lib/ld-saeos-x86_64.so.1
    entry "$SAEOS_SDK/lib/libc.so.1" /lib/libc.so.1
    for library in libunwind.so.1 libc++abi.so.1 libc++.so.1; do
        entry "$stage/lib/$library" "/usr/lib/$library"
    done
    for library in libhyprutils.so.13 libaquamarine.so.15 libpixman-1.so.0 libdrm.so.2 \
        libdrm_amdgpu.so.1 libgbm.so.1 libEGL.so.1 libGLESv2.so.2 libgallium-25.0.7.so libz.so.1 \
        libwayland-client.so.0 libwayland-server.so.0 gbm/dri_gbm.so; do
        "${SAEOS_STRIP:-llvm-strip}" -o "$out/lib/$library" "$usr/lib/$library"
        entry "$out/lib/$library" "/usr/lib/$library"
    done
    entry "$out/aq-demo" /bin/aq-demo
    entry "$out/run" /test/run
    entry "$out/crash.so" /test/crash.so
    for test in attachments output; do
        entry "$work/build/aquamarine/$test" "/test/$test"
    done
    printf '[[directory]]\ntarget = "/tmp"\nmode = 0o1777\n\n'
} > "$out/image.toml"
