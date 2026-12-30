#!/usr/bin/env bash
# Build the runtime test twice and write a manifest for its image. The second
# copy names libc first, so that libc's _Unwind_* stubs come before libunwind.
set -euo pipefail
port=$(cd -- "$(dirname -- "$0")" && pwd)
export SAEOS_SDK=$(realpath "$1")
stage=$(realpath "$2")
out=$(realpath -m "$3")

entry() {
    printf '[[file]]\nsource = "%s"\ntarget = "%s"\nmode = 0o755\n\n' "$(realpath "$1")" "$2"
}
cxx() {
    "$stage/saeos-c++" -std=c++26 -O2 -Wall -Wextra -Werror "$@"
}
mkdir -p "$out"
manifest=$out/image.toml
{
    entry "$SAEOS_SDK/lib/ld-saeos-x86_64.so.1" /lib/ld-saeos-x86_64.so.1
    entry "$SAEOS_SDK/lib/libc.so.1" /lib/libc.so.1
    for library in libunwind libc++abi libc++; do
        entry "$stage/lib/$library.so.1" "/usr/lib/$library.so.1"
    done
    printf '[[directory]]\ntarget = "/tmp"\nmode = 0o1777\n\n'
} > "$manifest"
for order in unwind-first libc-first; do
    dir=$out/$order
    first=()
    [[ $order != libc-first ]] || first=(-lc)
    mkdir -p "$dir"
    for library in throw call; do
        cxx -shared "$port/$library.cpp" -Wl,-soname,"lib$library-$order.so" \
            -o "$dir/lib$library.so" "${first[@]}"
        entry "$dir/lib$library.so" "/usr/lib/lib$library-$order.so" >> "$manifest"
    done
    cxx -shared "$port/plugin.cpp" "${first[@]}" "$dir/libthrow.so" -o "$dir/plugin.so"
    entry "$dir/plugin.so" /usr/lib/plugin-$order.so >> "$manifest"
    cxx "$port/main.cpp" "${first[@]}" "$dir/libthrow.so" "$dir/libcall.so" -o "$dir/test"
    entry "$dir/test" "/test/$order" >> "$manifest"
done
