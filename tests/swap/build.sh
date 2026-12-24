#!/bin/sh
# Builds harness, release tool and test cores into $1, with $2 as sanitizer flags. The key is made in a temporary HOME.
set -eu
out=$1; san=${2:-}; cores=${3:-51}
here=$(cd "$(dirname "$0")" && pwd); root=$here/../..
mkdir -p "$out/feed" "$out/mods"
flags="-std=gnu11 -O1 -g -Wall -Wextra -Wshadow -Werror -D_GNU_SOURCE $san"
base=$(ls "$root"/core/base/*.c)
clang $flags -o "$out/release" "$root/tools/release.c" "$root/core/update/meta.c" $base "$root"/third_party/monocypher/*.c -lpthread
clang $flags -o "$out/harness" "$here/harness.c" $(ls "$root"/host/host_core.c "$root"/host/host_side.c "$root"/host/host_trial.c "$root"/host/host_module*.c) \
    "$root/core/update/meta.c" $base "$root"/third_party/monocypher/*.c -lEGL -lGLESv2 -ldl -lpthread
export HOME="$out/home"; unset XDG_CONFIG_HOME; mkdir -p "$HOME"
[ -f "$HOME/.config/pipe/release.key" ] || "$out/release" keygen >/dev/null
"$out/release" public > "$out/key"
mkdir -p "$out/obj"; for f in $base; do clang $flags -fPIC -fvisibility=hidden -c "$f" -o "$out/obj/$(basename "$f" .c).o"; done
core() { # file build fault
    clang $flags -fPIC -fvisibility=hidden -shared -Wl,-Bsymbolic -DCORE_BUILD="$2ull" -DFAULT="$3" -o "$out/mods/$1" "$here/swap_core.c" "$out"/obj/*.o -lpthread
}
sign() { "$out/release" sign "$out/mods/$1" --platform "${3:-linux-x86_64}" --build "$2" --version test --abi "${4:-1}" -o "$out/feed" --install >/dev/null; }
core bundled.so 1000 0
i=0; while [ $i -lt "$cores" ]; do core c$i.so 200$((i + 100)) 0; sign c$i.so 200$((i + 100)); ln -sfn "200$((i + 100))" "$out/feed/n$i"; i=$((i + 1)); done
for f in 1 2 3 4 5 6 7 8 9; do core f$f.so 40000$f $f; sign f$f.so 40000$f; done
