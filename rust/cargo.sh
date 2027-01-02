#!/usr/bin/env bash
# cargo for SaeOS: cargo build --target x86_64-unknown-saeos
# The libc crate of crates.io does not know SaeOS, so ours takes its place.
set -euo pipefail
here=$(cd -- "$(dirname -- "$(realpath -- "$0")")" && pwd)
export RUSTC=$here/rustc
cargo=$(<"$here/../host")/bin/cargo
# Options go behind the command, which `cargo +toolchain` leaves first.
if [[ $# -eq 0 || $1 == -* ]]; then
    exec "$cargo" "$@"
fi
exec "$cargo" --config "patch.crates-io.libc.path='$(realpath "$here/../libc")'" "$@"
