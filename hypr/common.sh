# Shared by build.sh and hyprland.sh, which set port, distfiles and work.

# fetch <file> <url>
fetch() {
    local temporary
    [[ ! -f $distfiles/$1 ]] || return 0
    temporary=$(mktemp "$distfiles/$1.XXXXXX")
    curl -4 --connect-timeout 20 --fail --show-error --silent --location "$2" --output "$temporary"
    mv -- "$temporary" "$distfiles/$1"
}
# fetch_tag <name> <version> <owner/repository> <tag>
fetch_tag() {
    fetch "$1-$2.tar.gz" "https://github.com/$3/archive/refs/tags/$4.tar.gz"
}
hash_files() {
    find "$@" -type f -print0 | sort -z | xargs -0 sha256sum
}
# unpack <name> <archive>
unpack() {
    mkdir "$work/src/$1"
    tar -xf "$distfiles/$2" --strip-components=1 -C "$work/src/$1"
}
licenses() {
    local file
    for file in "$work/src/$1"/{LICENSE,COPYING}*; do
        [[ ! -f $file ]] || install -Dm644 "$file" "$SAEOS_SYSROOT/usr/share/licenses/$1/${file##*/}"
    done
    [[ -d $SAEOS_SYSROOT/usr/share/licenses/$1 ]]
}
# build <name> <cmake-option>...
build() {
    local name=$1
    shift
    cmake -S "$work/src/$name" -B "$work/build/$name" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$port/cross.cmake" -DCMAKE_INSTALL_PREFIX=/usr \
        -DCMAKE_INSTALL_LIBDIR=lib "$@"
    cmake --build "$work/build/$name"
    DESTDIR=$SAEOS_SYSROOT cmake --install "$work/build/$name"
    licenses "$name"
}
