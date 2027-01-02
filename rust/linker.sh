#!/usr/bin/env bash
# Link for SaeOS. libunwind goes first, because the C library exports empty
# functions of the same names and a panic would end in them.
set -euo pipefail
here=$(cd -- "$(dirname -- "$(realpath -- "$0")")" && pwd)
exec "$(<"$here/../sdk")/saeos-cc" -L"$(<"$here/../cxx")/lib" \
    -Wl,--no-as-needed -lunwind -Wl,--as-needed "$@"
