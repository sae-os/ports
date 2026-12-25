#!/usr/bin/env bash
# Cross-build ps from procps-ng 4.0.8 as a dynamic PIE against the SaeOS C SDK.
# The source is not patched: what ps needs, SaeOS has to provide.
set -euo pipefail
port="$(cd -- "$(dirname -- "$0")" && pwd)"
sdk="$(realpath "$1")"
root="$(realpath -m "$2")"
name=procps-ng-4.0.8
mirror=https://downloads.sourceforge.net/project/procps-ng/Production
mkdir -p "$root"/{distfiles,procps/bin}

while read -r hash release; do
    file="$root/distfiles/$release"
    if [[ ! -f "$file" ]]; then
        curl --fail --show-error --silent --location "$mirror/$release" -o "$file.part"
        printf '%s  %s\n' "$hash" "$file.part" | sha256sum -c -
        mv -- "$file.part" "$file"
    fi
    printf '%s  %s\n' "$hash" "$file" | sha256sum -c -
done < "$port/distfiles.sha256"

build_key=$(
    {
        sha256sum "$0" "$port/distfiles.sha256"
        find "$sdk/include" "$sdk/lib" "$sdk/saeos-cc" -type f -print0 | sort -z | xargs -0 sha256sum
        "${SAEOS_CLANG:-clang}" --version
    } | sha256sum | cut -d' ' -f1
)
# Written last, so it never names a build that failed.
stamp="$root/procps/.build-key"
if [[ -f "$stamp" && "$(<"$stamp")" == "$build_key" \
    && -f "$root/procps/bin/ps" && -f "$root/procps/COPYING.LIB" ]]; then
    exit 0
fi

# One directory per key: no build sees objects made with another SDK.
work="$root/procps/build-${build_key:0:16}"
src="$work/$name"
mkdir -p "$work"
tar -xJf "$root/distfiles/$name.tar.xz" -C "$work"

# Programs are dynamic PIEs. The library of procps is linked into ps.
cc="$work/saeos-cc-dyn"
cat > "$cc" <<EOF
#!/usr/bin/env bash
for argument in "\$@"; do
    case "\$argument" in
        -c|-S|-E|-M|-MM|-fsyntax-only|--version|-dump*|-print-*)
            exec "$sdk/saeos-cc" -fPIC "\$@" ;;
    esac
done
exec "$sdk/saeos-cc" -pie "\$@"
EOF
chmod +x "$cc"

(
    cd "$src"
    # The host triple selects code for Linux interfaces, which SaeOS has.
    ./configure --host=x86_64-unknown-linux-gnu --disable-shared --enable-static \
        --disable-nls --without-ncurses --disable-kill --disable-pidwait \
        CC="$cc" CFLAGS="-O2 -std=gnu17 -fPIE" \
        AR="${SAEOS_AR:-llvm-ar}" RANLIB="${SAEOS_RANLIB:-llvm-ranlib}" \
        ac_cv_func_malloc_0_nonnull=yes ac_cv_func_realloc_0_nonnull=yes
    unset MAKEFLAGS MFLAGS
    make -j "${SAEOS_PORT_JOBS:-4}" src/ps/pscommand
)

install -m 755 "$src/src/ps/pscommand" "$root/procps/bin/ps"
"${SAEOS_STRIP:-llvm-strip}" --strip-unneeded "$root/procps/bin/ps"
install -m 644 "$src/COPYING" "$src/COPYING.LIB" "$root/procps/"
printf '%s\n' "$build_key" > "$stamp"
