#!/usr/bin/env bash
# Cross-build GLES2 + GBM wlroots 0.18.2 (backend/saeos) into an isolated
# sysroot layered over desktop + graphics without disturbing default Pixman builds.
set -euo pipefail
port=$(realpath "$(dirname "$0")")
wl=$(realpath "$port/../wayland")
export SAEOS_SDK=$(realpath "$1")
dist=$(realpath "$2")
desktop=$(realpath "$3")/sysroot
graphics=$(realpath "$4")/sysroot
out=$(realpath -m "$5")
jobs=${SAEOS_GRAPHICS_JOBS:-8}

export SAEOS_SYSROOT="$out/sysroot"
export SAEOS_CLANG="${SAEOS_CLANG:-clang}"
export SAEOS_AR="${SAEOS_AR:-llvm-ar}"
export SAEOS_RANLIB="${SAEOS_RANLIB:-llvm-ranlib}"
export SAEOS_STRIP="${SAEOS_STRIP:-llvm-strip}"

mkdir -p "$out" "$SAEOS_SYSROOT"
exec 9>"$out/.lock"
flock 9

stamp_file="$out/.stamp"
key=$(
    find "$wl/wlroots-saeos" "$desktop/usr/include" -type f -print0 | sort -z | xargs -0 sha256sum
    sha256sum "$0" "$dist/wlroots-0.18.2.tar.gz" \
        "$graphics/usr/lib/libEGL.so.1" "$graphics/usr/lib/libGLESv2.so.2" \
        "$graphics/usr/lib/libgbm.so.1" "$graphics/usr/lib/libdrm.so.2" \
        "$graphics"/usr/lib/libgallium-*.so \
        "$SAEOS_SDK/include/saeos/display.h"
)
key=$(printf '%s' "$key" | sha256sum)
if [[ -f "$stamp_file" && "$(<"$stamp_file")" == "$key" && -f "$SAEOS_SYSROOT/usr/lib/libwlroots-0.18.so" ]]; then
    echo "GL desktop wlroots is current"
    exit 0
fi

rm -rf "$SAEOS_SYSROOT" "$out/src" "$out/build"
mkdir -p "$SAEOS_SYSROOT" "$out/src"

# Merge desktop sysroot first, then overlay real libdrm/GBM/EGL/GLES2 on top
# so real xf86drm.h and libdrm.pc replace the headers-only desktop stubs.
cp -a "$desktop/." "$SAEOS_SYSROOT/"
rm -f "$SAEOS_SYSROOT/usr/include/xf86drm.h" "$SAEOS_SYSROOT/usr/include/drm_fourcc.h"
cp -a "$graphics/." "$SAEOS_SYSROOT/"
# wlroots includes <drm_fourcc.h> directly alongside <libdrm/drm_fourcc.h>.
cp "$graphics/usr/include/libdrm/drm_fourcc.h" "$SAEOS_SYSROOT/usr/include/drm_fourcc.h"

bash "$wl/meson-cross.sh" "$SAEOS_SDK" "$SAEOS_SYSROOT" "$out/cross.ini"

wlr_src="$out/src/wlroots-0.18.2"
mkdir -p "$wlr_src"
tar -xf "$dist/wlroots-0.18.2.tar.gz" -C "$wlr_src" --strip-components=1

cp -r "$wl/wlroots-saeos/backend/saeos" "$wlr_src/backend/saeos"
install -m 644 "$wl/wlroots-saeos/include/wlr/backend/saeos.h" \
    "$wlr_src/include/wlr/backend/saeos.h"

python3 - "$wlr_src" <<'PY'
from pathlib import Path
import sys

root = Path(sys.argv[1])

opts = root / "meson_options.txt"
t = opts.read_text()
if "'saeos'" not in t:
    t = t.replace("'drm', 'libinput', 'x11'", "'drm', 'libinput', 'x11', 'saeos'")
    opts.write_text(t)

mb = root / "meson.build"
t = mb.read_text()
if "'saeos-backend'" not in t:
    t = t.replace(
        "'x11-backend': false,",
        "'x11-backend': false,\n\t'saeos-backend': false,",
    )
mb.write_text(t)

bmb = root / "backend/meson.build"
t = bmb.read_text()
if "'saeos'" not in t:
    t = t.replace(
        "all_backends = ['drm', 'libinput', 'x11']",
        "all_backends = ['drm', 'libinput', 'x11', 'saeos']",
    )
    t = t.replace(
        "if 'x11' in backends",
        "if 'saeos' in backends\n\tsubdir('saeos')\n\tfeatures += { 'saeos-backend': true }\nendif\n\nif 'x11' in backends",
    )
    bmb.write_text(t)

cfg = root / "include/wlr/config.h.in"
if cfg.exists():
    t = cfg.read_text()
    if "WLR_HAS_SAEOS_BACKEND" not in t:
        t += "\n#mesondefine WLR_HAS_SAEOS_BACKEND\n"
        cfg.write_text(t)

hmb = root / "include/wlr/backend/meson.build"
if hmb.exists():
    t = hmb.read_text()
    if "'saeos.h'" not in t:
        t = t.replace("'headless.h',", "'headless.h',\n\t'saeos.h',")
        hmb.write_text(t)

bc = root / "backend/backend.c"
t = bc.read_text()
if "wlr/backend/saeos.h" not in t:
    t = "#include <wlr/config.h>\n#if WLR_HAS_SAEOS_BACKEND\n#include <wlr/backend/saeos.h>\n#endif\n" + t
    hook = """
#if WLR_HAS_SAEOS_BACKEND
\tstruct wlr_backend *saeos = wlr_saeos_backend_create(loop);
\tif (saeos != NULL) {
\t\twlr_multi_backend_add(multi, saeos);
\t\tif (!auto_backend_monitor_create(multi, saeos)) {
\t\t\tgoto error;
\t\t}
\t\tgoto success;
\t}
#endif
"""
    t = t.replace("\t// Attempt DRM+libinput", hook + "\t// Attempt DRM+libinput")
    bc.write_text(t)

shm = root / "util/shm.c"
t = shm.read_text()
if "memfd_create" not in t:
    saeos_pair = """bool allocate_shm_file_pair(size_t size, int *rw_fd_ptr, int *ro_fd_ptr) {
#ifdef __saeos__
\t{
\t\tint rw_fd = memfd_create("wlroots-shm", MFD_CLOEXEC);
\t\tif (rw_fd < 0) {
\t\t\treturn false;
\t\t}
\t\tint ret;
\t\tdo {
\t\t\tret = ftruncate(rw_fd, size);
\t\t} while (ret < 0 && errno == EINTR);
\t\tif (ret < 0) {
\t\t\tclose(rw_fd);
\t\t\treturn false;
\t\t}
\t\tint ro_fd = fcntl(rw_fd, F_DUPFD_CLOEXEC, 0);
\t\tif (ro_fd < 0) {
\t\t\tclose(rw_fd);
\t\t\treturn false;
\t\t}
\t\t*rw_fd_ptr = rw_fd;
\t\t*ro_fd_ptr = ro_fd;
\t\treturn true;
\t}
#endif
"""
    t = t.replace(
        "bool allocate_shm_file_pair(size_t size, int *rw_fd_ptr, int *ro_fd_ptr) {\n",
        saeos_pair,
    )
    shm.write_text(t)
PY

meson setup "$out/build" "$wlr_src" \
    --cross-file "$out/cross.ini" \
    --prefix=/usr \
    --libdir=lib \
    --buildtype=release \
    --default-library=shared \
    -Dwerror=false \
    -Dbackends=saeos \
    -Drenderers=gles2 \
    -Dallocators=gbm \
    -Dsession=disabled \
    -Dxwayland=disabled \
    -Dexamples=false \
    -Dxcb-errors=disabled \
    -Dcolor-management=disabled

ninja -C "$out/build" -j"$jobs"
DESTDIR="$SAEOS_SYSROOT" ninja -C "$out/build" install
printf '%s\n' "$key" > "$stamp_file"
echo "=== GLES2/GBM wlroots built successfully in $SAEOS_SYSROOT ==="
