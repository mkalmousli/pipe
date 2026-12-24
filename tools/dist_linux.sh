#!/bin/sh
# After `make release`: packs out/linux-release into out/dist/pipe-linux-x86_64.tar.gz and puts the core for the
# live update beside it.
set -eu
cd "$(dirname "$0")/.."
from=out/linux-release; dist=out/dist
runtime=out/linux/runtime
for f in $from/pipe $from/core.so $runtime; do [ -e "$f" ] || { echo "missing $f: run make release" >&2; exit 1; }; done
rm -rf "$dist/pipe"; mkdir -p "$dist/pipe"
cp -R "$from/pipe" "$from/core.so" "$runtime" "$dist/pipe/"
cp LICENSE THIRD_PARTY.md assets/pipe.svg tools/install.sh "$dist/pipe/"
mkdir "$dist/pipe/licenses"
for d in mbedtls monocypher quickjs stb webp; do
    for f in third_party/$d/LICENSE third_party/$d/LICENCE.md third_party/$d/COPYING; do
        if [ -f "$f" ]; then cp "$f" "$dist/pipe/licenses/$d.txt"; fi
    done
done
cp assets/fonts/OFL.txt "$dist/pipe/licenses/inter.txt"
chmod 755 "$dist/pipe/install.sh" "$dist/pipe/pipe"
tar --owner=0 --group=0 --numeric-owner -C "$dist" -czf "$dist/pipe-linux-x86_64.tar.gz" pipe
rm -rf "$dist/pipe"
cp "$from/core.so" "$dist/core-linux-x86_64.so"
cp tools/install.sh "$dist/install.sh"
ls -l "$dist"
