#!/usr/bin/env bash
# Build a Rust toolchain for SaeOS: the compiler of this workspace with a
# standard library that knows SaeOS. Nothing outside <work> changes.
# usage: build.sh <c-sdk> <c++-stage|static> <work>
set -euo pipefail

port=$(cd -- "$(dirname -- "$0")" && pwd)
root=$(cd -- "$port/../../.." && pwd)
sdk=$(realpath "$1")
if [[ $2 == static ]]; then
    cxx=
    features=(--no-default-features --features optimize_for_size)
else
    cxx=$(realpath "$2")
    features=(--features panic-unwind,backtrace)
fi
work=$(realpath -m "$3")
toolchain=$work/toolchain
target=x86_64-unknown-saeos
spec=$root/userspace/$target.json
mkdir -p "$work"
exec 9>"$work/.lock"
flock 9
. "$port/../hypr/common.sh"
host=$(cd "$root" && rustc --print sysroot)
triple=$(rustc -vV | sed -n 's/^host: //p')
library=$host/lib/rustlib/src/rust/library

# The types that src/unix/mod.rs of the crate, or libc-extra.rs, has already.
skip=group,utimbuf,timeval,timespec,hostent,pollfd,servent,locale_t,pid_t,uid_t,gid_t,in_addr_t
skip+=,in_port_t,ssize_t,rusage,stat,sigaction,environ,DIR,ioctl
skip+=,STDIN_FILENO,STDOUT_FILENO,STDERR_FILENO
skip+=,PTHREAD_MUTEX_INITIALIZER,PTHREAD_COND_INITIALIZER,PTHREAD_RWLOCK_INITIALIZER,PTHREAD_ONCE_INIT
(cd "$root" && cargo run --quiet -p mkheaders -- --rust "$work/module.rs" --skip "$skip")

sources=("$port"/{build,rustc,cargo,linker}.sh "$spec" "$port"/{layout.py,libc-extra.rs,libc.patch,std.patch})
if [[ -z $cxx ]]; then
    archives=("$sdk/lib/"lib{m,dl,pthread,rt,util}.a)
    sources+=("$sdk/lib/libc.a" "$sdk/lib/crt1.o" "$sdk/lib/user.ld" "${archives[@]}")
fi
key=$({ echo "$cxx"; rustc -vV; hash_files "${sources[@]}" "$work/module.rs" "$sdk/include" "$sdk/saeos-cc"; } |
    sha256sum | cut -d' ' -f1)
if [[ -f $work/ready && $(<"$work/ready") == "$key" ]]; then
    exit 0
fi
rm -rf -- "$work/ready" "$work/src" "$work/build" "$toolchain"
mkdir -p "$work/src/libc" "$toolchain/bin" "$toolchain/lib/rustlib/$target/lib"

cp -r "$library" "$work/src/library"
rm -rf -- "$work/src/library/target"
patch -s -d "$work/src/library" -p1 < "$port/std.patch"
cp -r "$library"/vendor/libc-*/. "$work/src/libc"
rm "$work/src/libc/.cargo-checksum.json"
patch -s -d "$work/src/libc" -p1 < "$port/libc.patch"
mkdir "$work/src/libc/src/unix/saeos"
{
    echo '//! SaeOS, from its C library.'
    echo
    echo '// The crate declares many of these for every Unix, and its names win.'
    echo '#![allow(dead_code, clashing_extern_declarations)]'
    echo
    echo 'use crate::prelude::*;'
    echo 'use crate::*;'
    echo
    cat "$work/module.rs" "$port/libc-extra.rs"
} > "$work/src/libc/src/unix/saeos/mod.rs"

echo "$host" > "$toolchain/host"
if [[ -z $cxx ]]; then
    # Both libc and the application bring Rust allocator and panic handlers.
    # Rename private Rust definitions and their references together, leaving
    # the C ABI and the original SDK intact.
    private=$toolchain/static
    mkdir -p "$private/lib"
    cp "$sdk/saeos-cc" "$private/"
    cp "$sdk/lib/"{crt1.o,user.ld} "${archives[@]}" "$private/lib/"
    "${SAEOS_NM:-llvm-nm}" --defined-only --extern-only -j "$sdk/lib/libc.a" |
        awk '/^_R/ {print $1, "__saeos_libc_" $1}' | sort -u > "$work/rename"
    llvm-objcopy --redefine-syms="$work/rename" "$sdk/lib/libc.a" "$private/lib/libc.a"
    echo "$private" > "$toolchain/sdk"
else
    echo "$sdk" > "$toolchain/sdk"
fi
echo "$cxx" > "$toolchain/cxx"
for tool in rustc cargo linker; do
    install -m755 "$port/$tool.sh" "$toolchain/bin/$tool"
done
ln -s "$host/bin/rustdoc" "$toolchain/bin/rustdoc"
ln -s "$host/lib/rustlib/$triple" "$toolchain/lib/rustlib/$triple"
ln -s "$work/src/libc" "$toolchain/libc"
python3 - "$spec" "$toolchain" "$target" "$cxx" <<'PYTHON'
import json
from pathlib import Path
import sys

spec, root, target, cxx = sys.argv[1:]
config = json.loads(Path(spec).read_text())
config["linker"] = str(Path(root) / "bin/linker")
if not cxx:
    config.update({
        "panic-strategy": "abort",
        "default-uwtable": False,
        "relocation-model": "static",
        "tls-model": "local-exec",
        "position-independent-executables": False,
        "dynamic-linking": False,
        "crt-static-default": True,
        "crt-static-respected": True,
    })
out = Path(root) / "lib/rustlib" / target / "target.json"
out.write_text(json.dumps(config, indent=2) + "\n")
PYTHON

# The compiler accepts only crates that were built with this metadata and flag
# as its own standard library.
cd "$work/src/library"
CARGO_TARGET_DIR=$work/build __CARGO_DEFAULT_LIB_METADATA=saeos RUSTC_BOOTSTRAP=1 \
    RUSTC=$toolchain/bin/rustc RUSTFLAGS='-Zforce-unstable-if-unmarked -Cembed-bitcode=yes' \
    "$host/bin/cargo" build --release --manifest-path sysroot/Cargo.toml --target "$target" \
    "${features[@]}"
cp "$work/build/$target"/release/build/*/*/out/*.rlib "$toolchain/lib/rustlib/$target/lib/"
python3 "$port/layout.py" "$work/src/libc" "$toolchain/bin/rustc" "$sdk" "$work/layout"
echo "$key" > "$work/ready"
