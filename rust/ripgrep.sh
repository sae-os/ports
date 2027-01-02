#!/usr/bin/env bash
# Build ripgrep for SaeOS, from the unchanged source.
# usage: ripgrep.sh <distfiles> <work>
set -euo pipefail

port=$(cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$1"
distfiles=$(realpath "$1")
work=$(realpath "$2")
. "$port/../hypr/common.sh"

name=ripgrep-14.1.1
# Of the crates that it needs, Cargo.lock has the checksums.
fetch "$name.crate" "https://static.crates.io/crates/ripgrep/$name.crate"
(cd "$distfiles" && sha256sum --quiet -c "$port/ripgrep.sha256")

key=$({ cat "$work/ready"; hash_files "$port/ripgrep.sh" "$port/ripgrep.sha256"; } | sha256sum)
[[ ! -f $work/ripgrep.ready || $(<"$work/ripgrep.ready") != "$key" ]] || exit 0

# Cargo fingerprints the compiler version but a rebuilt SaeOS sysroot
# can change crate metadata without changing that version.
rm -rf -- "$work/src/ripgrep" "$work/ripgrep" "$work/ripgrep.ready" \
    "$work/ripgrep-build/x86_64-unknown-saeos"
mkdir -p "$work/src" "$work/ripgrep/bin"
unpack ripgrep "$name.crate"
cd "$work/src/ripgrep"
# It is not a part of the workspace around it.
printf '\n[workspace]\n' >> Cargo.toml
export CARGO_TARGET_DIR=$work/ripgrep-build
# Or it shows the commit of the repository around it as its own.
export GIT_CEILING_DIRECTORIES=$work/src
cargo=$work/toolchain/bin/cargo
# The toolchain has its own libc crate, which is newer than that in the lock file.
"$cargo" update --quiet --package libc
"$cargo" build --release --locked --target x86_64-unknown-saeos
llvm-strip --strip-debug -o "$work/ripgrep/bin/rg" "$CARGO_TARGET_DIR/x86_64-unknown-saeos/release/rg"

# The licenses of all that is in the program.
"$cargo" metadata --locked --format-version 1 --filter-platform x86_64-unknown-saeos |
    python3 "$port/licenses.py" ripgrep "$work/ripgrep/licenses"
install -Dm644 "$(<"$work/toolchain/host")/share/doc/rust/COPYRIGHT-library.html" \
    "$work/ripgrep/licenses/rust/COPYRIGHT-library.html"
echo "$key" > "$work/ripgrep.ready"
