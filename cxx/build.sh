#!/usr/bin/env bash
# Build libunwind, libc++abi and libc++ as shared libraries with exceptions.
# The static runtime in ../llvm has none. Both use its archive and patch.
set -euo pipefail

port=$(cd -- "$(dirname -- "$0")" && pwd)
llvm=$port/../llvm
sdk=$(realpath "$1")
distfiles=$(realpath -m "$2")
work=$(realpath -m "$3")
jobs=${SAEOS_LLVM_JOBS:-6}
stage=$work/stage
mkdir -p "$work"
exec 9>"$work/.lock"
flock 9
bash "$llvm/build.sh" "$sdk" "$distfiles" "$work/fetch" fetch
version=$(sed -n 's/^version=//p' "$llvm/build.sh")
archive=$distfiles/llvm-project-$version.src.tar.xz

export SAEOS_SDK=$sdk
export SAEOS_CLANG=$(command -v "${SAEOS_CLANG:-clang}")
export SAEOS_CLANGXX=$(command -v "${SAEOS_CLANGXX:-clang++}")
export SAEOS_LLVM_AR=$(command -v "${SAEOS_AR:-llvm-ar}")
export SAEOS_LLVM_RANLIB=$(command -v "${SAEOS_RANLIB:-llvm-ranlib}")
export SAEOS_CLANG_RESOURCE=$("$SAEOS_CLANG" -print-resource-dir)
export SAEOS_BUILTINS=$stage/lib/saeos/libclang_rt.builtins.a

hash_files() {
    find "$@" -type f -print0 | sort -z | xargs -0 sha256sum
}
source_key=$({ printf '%s\n' "$version"; hash_files "$llvm/build.sh" "$llvm/saeos.patch"; } |
    sha256sum | cut -d' ' -f1)
key=$({ printf '%s\n' "$source_key"; "$SAEOS_CLANG" --version
    hash_files "$port/build.sh" "$port/cross.cmake" "$port/libunwind.map" "$port/saeos-c++"
    hash_files "$sdk/include" "$sdk/lib"; } | sha256sum | cut -d' ' -f1)
if [[ -f $work/ready && $(<"$work/ready") == "$key" ]]; then
    exit 0
fi
rm -rf -- "$work/ready" "$work/builtins" "$work/runtimes" "$stage"

src=$work/src
if [[ ! -f $work/source-key || $(<"$work/source-key") != "$source_key" ]]; then
    rm -rf -- "$src" "$work/source-key"
    mkdir -p "$src"
    # The LLVM directories hold build modules and the other files to patch.
    top=llvm-project-$version.src
    tar -xJf "$archive" --strip-components=1 -C "$src" \
        "$top"/{cmake,runtimes,libunwind,libcxxabi,libcxx,libc,compiler-rt} \
        "$top"/llvm/{cmake,utils,include/llvm/ADT,lib/Support}
    patch -d "$src" -p1 < "$llvm/saeos.patch"
    printf '%s\n' "$source_key" > "$work/source-key"
fi

common=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$port/cross.cmake"
    -DCMAKE_INSTALL_PREFIX="$stage" -DCMAKE_INSTALL_LIBDIR=lib
    -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_DOCS=OFF)

cmake -S "$src/compiler-rt/lib/builtins" -B "$work/builtins" "${common[@]}" \
    -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON -DCOMPILER_RT_INCLUDE_TESTS=OFF
cmake --build "$work/builtins" --parallel "$jobs"
mkdir -p "$stage/lib/saeos"
install -m 644 "$(find "$work/builtins" -name 'libclang_rt.builtins*.a' -print -quit)" "$SAEOS_BUILTINS"

# The dynamic linker unlocks before it runs dl_iterate_phdr callbacks, so
# libunwind must not cache what they see.
cmake -S "$src/runtimes" -B "$work/runtimes" "${common[@]}" \
    -DLLVM_ENABLE_RUNTIMES='libunwind;libcxxabi;libcxx' \
    -DLIBUNWIND_ENABLE_SHARED=ON -DLIBUNWIND_ENABLE_STATIC=OFF -DLIBUNWIND_USE_COMPILER_RT=ON \
    -DLIBUNWIND_USE_FRAME_HEADER_CACHE=OFF \
    -DLIBUNWIND_HAS_DL_LIB=OFF -DLIBUNWIND_HAS_PTHREAD_LIB=OFF \
    -DLIBCXXABI_ENABLE_SHARED=ON -DLIBCXXABI_ENABLE_STATIC=OFF -DLIBCXXABI_USE_COMPILER_RT=ON \
    -DLIBCXXABI_ENABLE_EXCEPTIONS=ON -DLIBCXXABI_USE_LLVM_UNWINDER=ON \
    -DLIBCXXABI_ENABLE_STATIC_UNWINDER=OFF \
    -DLIBCXXABI_ENABLE_THREADS=ON -DLIBCXXABI_HAS_PTHREAD_API=ON \
    -DLIBCXXABI_HAS_C_LIB=OFF -DLIBCXXABI_HAS_DL_LIB=OFF -DLIBCXXABI_HAS_PTHREAD_LIB=OFF \
    -DLIBCXX_ENABLE_SHARED=ON -DLIBCXX_ENABLE_STATIC=OFF -DLIBCXX_USE_COMPILER_RT=ON \
    -DLIBCXX_ENABLE_EXCEPTIONS=ON -DLIBCXX_ENABLE_RTTI=ON -DLIBCXX_CXX_ABI=libcxxabi \
    -DLIBCXX_ENABLE_THREADS=ON -DLIBCXX_HAS_PTHREAD_API=ON \
    -DLIBCXX_HAS_C_LIB=OFF -DLIBCXX_HAS_PTHREAD_LIB=OFF -DLIBCXX_HAS_RT_LIB=OFF -DLIBCXX_HAS_ATOMIC_LIB=OFF \
    -DLIBCXX_ENABLE_ABI_LINKER_SCRIPT=ON -DLIBCXX_INCLUDE_BENCHMARKS=OFF \
    -DLIBCXX_ENABLE_LOCALIZATION=ON -DLIBCXX_ENABLE_WIDE_CHARACTERS=ON \
    -DLIBCXX_ENABLE_FILESYSTEM=ON -DLIBCXX_ENABLE_TIME_ZONE_DATABASE=OFF -DLIBCXX_ENABLE_RANDOM_DEVICE=ON \
    -DLIBCXX_EXTRA_SITE_DEFINES='_LIBCPP_PROVIDES_DEFAULT_RUNE_TABLE;_LIBCPP_USING_DEV_RANDOM'
cmake --build "$work/runtimes" --parallel "$jobs"
cmake --install "$work/runtimes"

# Callers must bind to these versions and not to libc's stubs.
if "${SAEOS_READELF:-readelf}" --dyn-syms -W "$stage/lib/libc++abi.so.1" |
    grep ' UND _Unwind_' | grep -v '@LIBUNWIND_1.0'; then
    echo 'libc++abi does not use libunwind' >&2
    exit 1
fi
install -m 755 "$port/saeos-c++" "$stage/saeos-c++"
mkdir -p "$stage/share/licenses"
for component in libunwind libcxxabi libcxx compiler-rt; do
    install -m 644 "$src/$component/LICENSE.TXT" "$stage/share/licenses/$component.txt"
done
printf '%s\n' "$key" > "$work/ready"
