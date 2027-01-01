#!/usr/bin/env bash
# Build the tests and write the manifests for their images. The race does not
# need the music, the textures and the other tracks.
# usage: build.sh <c-sdk> <c++-stage> <games-work> <out>
set -euo pipefail
test=$(cd -- "$(dirname -- "$0")" && pwd)
export SAEOS_SDK=$(realpath "$1")
stage=$(realpath "$2")
work=$(realpath "$3")
out=$(realpath -m "$4")
usr=$work/sysroot/usr
mojoal=$work/src/supertuxkart/lib/mojoal
data=usr/share/supertuxkart/data

rm -rf -- "$out/race" "$out/root" "$out/drawn"
mkdir -p "$out/sound" "$out/race" "$out/root/$data"/{tracks,karts,music,textures,replay,po}
cc=("$SAEOS_SDK/saeos-cc" -pie -O2)
"${cc[@]}" -std=c11 -Wall -Wextra -Werror "$test/run.c" -o "$out/run"
"${cc[@]}" -w -isystem "$usr/include" -isystem "$usr/include/SDL2" -I"$mojoal" -c "$mojoal/mojoal.c" -o "$out/mojoal.o"
"${cc[@]}" -std=c11 -Wall -Wextra -Werror -isystem "$usr/include" -isystem "$usr/include/SDL2" -I"$mojoal" \
    "$test/sound.c" "$out/mojoal.o" -L"$usr/lib" -Wl,-rpath-link,"$usr/lib" -lSDL2 -o "$usr/bin/games-sound"

for source in "$usr/${data#usr/}"/*; do
    case ${source##*/} in
        music | textures | tracks | karts | replay | po) ;;
        *) cp -al "$source" "$out/root/$data/" ;;
    esac
done
cp -al "$usr/${data#usr/}/music/"*.music "$out/root/$data/music/"
cp -al "$usr/${data#usr/}/textures/"*.xml "$out/root/$data/textures/"
cp -al "$usr/${data#usr/}/tracks/olivermath" "$out/root/$data/tracks/"
cp -al "$usr/${data#usr/}/karts/"{tux,gnu,sara_the_racer} "$out/root/$data/karts/"

# The same with all textures, for a race that is drawn.
mkdir -p "$out/drawn"
cp -al "$out/root" "$out/drawn/root"
for part in textures karts; do
    rm -rf -- "$out/drawn/root/$data/$part"
    cp -al "$usr/${data#usr/}/$part" "$out/drawn/root/$data/"
done

image() {
    python3 "$test/../../hypr/image.py" "$stage" "$work/sysroot" "$out/$1" "$2"
    cat >> "$out/$1/image.toml" <<TOML
[[file]]
source = "$SAEOS_SDK/lib/ld-saeos-x86_64.so.1"
target = "/lib/ld-saeos-x86_64.so.1"
mode = 0o755

[[file]]
source = "$SAEOS_SDK/lib/libc.so.1"
target = "/lib/libc.so.1"
mode = 0o755

[[file]]
source = "$out/run"
target = "/test/run"
mode = 0o755

[[directory]]
target = "/tmp"
mode = 0o1777
TOML
}
image sound games-sound
image race supertuxkart
printf '\n[[tree]]\nsource = "%s"\ntarget = "/"\n' "$out/root" >> "$out/race/image.toml"
