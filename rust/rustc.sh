#!/usr/bin/env bash
# rustc with the standard library of SaeOS beside that of this computer.
set -euo pipefail
here=$(cd -- "$(dirname -- "$(realpath -- "$0")")" && pwd)
for arg in "$@"; do
    [[ $arg != --sysroot* ]] || exec "$(<"$here/../host")/bin/rustc" "$@"
done
exec "$(<"$here/../host")/bin/rustc" --sysroot "$here/.." -Zunstable-options "$@"
