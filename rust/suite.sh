#!/usr/bin/env bash
# Build the tests that come with Rust's library, and the manifest of an image
# that runs them: those of core, alloc and std.
# usage: suite.sh <work>
set -euo pipefail

port=$(cd -- "$(dirname -- "$0")" && pwd)
work=$(realpath "$1")
out=$work/suite
target=x86_64-unknown-saeos
rm -rf -- "$out"
mkdir -p "$out"
cd "$work/src/library"
# The same settings as in build.sh, so that both share the built crates.
for package in alloctests coretests std; do
    features=()
    [[ $package != std ]] || features=(--features panic-unwind,backtrace)
    CARGO_TARGET_DIR=$work/build __CARGO_DEFAULT_LIB_METADATA=saeos RUSTC_BOOTSTRAP=1 \
        RUSTC=$work/toolchain/bin/rustc \
        RUSTFLAGS='-Zforce-unstable-if-unmarked -Cembed-bitcode=yes' \
        "$(<"$work/toolchain/host")/bin/cargo" test --no-run --release --target "$target" \
        --package "$package" "${features[@]}" --lib --tests --message-format json \
        --config 'term.quiet=true' > "$out/$package.json"
done

# file <source> <target>
file() {
    printf '[[file]]\nsource = "%s"\ntarget = "%s"\nmode = 0o755\n\n' "$1" "$2" >> "$out/image.toml"
}
python3 - "$out"/*.json > "$out/programs" <<'EOF'
import json
import sys

for path in sys.argv[1:]:
    for line in open(path):
        message = json.loads(line)
        if message["reason"] != "compiler-artifact" or not message["executable"]:
            continue
        name, kinds = message["target"]["name"], message["target"]["kind"]
        if "bench" not in kinds:
            print(name + ("-lib" if "lib" in kinds else ""), message["executable"])
EOF
while read -r name program; do
    llvm-strip --strip-debug -o "$out/$name" "$program"
    file "$name" "/test/suite/$name"
    # A line of skip.txt is a program, a test and the reason.
    echo "$name$(awk -v name="$name" '$1 == name { printf " %s", $2 }' "$port/skip.txt")"
done < "$out/programs" > "$out/list"
file list /test/suite/list
file "$work/test/$target/release/rust-test" /test/rust
file "$(<"$work/toolchain/cxx")/lib/libunwind.so.1" /lib/libunwind.so.1
