#!/usr/bin/env bash
# Link for SaeOS. libunwind goes first, because the C library exports empty
# functions of the same names and a panic would end in them.
set -euo pipefail
here=$(cd -- "$(dirname -- "$(realpath -- "$0")")" && pwd)
sdk=$(<"$here/../sdk")
cxx=$(<"$here/../cxx")
if [[ -z $cxx ]]; then
    # saeos-cc already passes --no-pie to LLD for static executables.
    args=()
    for arg in "$@"; do
        [[ $arg == -no-pie ]] || args+=("$arg")
    done
    exec "$sdk/saeos-cc" -L"$sdk/lib" "${args[@]}"
fi
exec "$sdk/saeos-cc" -L"$cxx/lib" \
    -Wl,--no-as-needed -lunwind -Wl,--as-needed "$@"
