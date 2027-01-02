#!/usr/bin/env bash
# Build a Rust toolchain for SaeOS: the compiler of this workspace with a
# standard library that knows SaeOS. Nothing outside <work> changes.
# usage: build.sh <c-sdk> <c++-stage> <work>
set -euo pipefail

port=$(cd -- "$(dirname -- "$0")" && pwd)
root=$(cd -- "$port/../../.." && pwd)
sdk=$(realpath "$1")
cxx=$(realpath "$2")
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
key=$({ rustc -vV; hash_files "${sources[@]}" "$work/module.rs" "$sdk/include" "$sdk/saeos-cc"; } |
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
echo "$sdk" > "$toolchain/sdk"
echo "$cxx" > "$toolchain/cxx"
for tool in rustc cargo linker; do
    install -m755 "$port/$tool.sh" "$toolchain/bin/$tool"
done
ln -s "$host/bin/rustdoc" "$toolchain/bin/rustdoc"
ln -s "$host/lib/rustlib/$triple" "$toolchain/lib/rustlib/$triple"
ln -s "$work/src/libc" "$toolchain/libc"
sed "s|^{|{\n  \"linker\": \"$toolchain/bin/linker\",|" "$spec" \
    > "$toolchain/lib/rustlib/$target/target.json"

# The compiler accepts only crates that were built with this metadata and flag
# as its own standard library.
cd "$work/src/library"
CARGO_TARGET_DIR=$work/build __CARGO_DEFAULT_LIB_METADATA=saeos RUSTC_BOOTSTRAP=1 \
    RUSTC=$toolchain/bin/rustc RUSTFLAGS='-Zforce-unstable-if-unmarked -Cembed-bitcode=yes' \
    "$host/bin/cargo" build --release --manifest-path sysroot/Cargo.toml --target "$target" \
    --features panic-unwind,backtrace
cp "$work/build/$target"/release/build/*/*/out/*.rlib "$toolchain/lib/rustlib/$target/lib/"
python3 "$port/layout.py" "$work/src/libc" "$toolchain/bin/rustc" "$sdk" "$work/layout"
echo "$key" > "$work/ready"
