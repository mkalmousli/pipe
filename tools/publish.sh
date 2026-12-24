#!/bin/bash
# Last step of .github/workflows/release.yml: signs what the build jobs left in in/ and makes the release.
set -euo pipefail
umask 077
shopt -s nullglob
keys=$(mktemp -d); trap 'rm -rf "$keys"' EXIT
export XDG_CONFIG_HOME=$keys
mkdir -p "$keys/pipe" feed
printf %s "$RELEASE_KEY" | base64 -d > "$keys/pipe/release.key"
printf %s "$KEYSTORE" | base64 -d > "$keys/android.keystore"
unset RELEASE_KEY KEYSTORE

cc -std=gnu11 -D_GNU_SOURCE -O1 -o "$keys/release" tools/release.c core/update/meta.c \
    core/base/{mem,str,files_posix,thread,log}.c third_party/monocypher/*.c -lpthread
[ "$("$keys/release" public)" = "$PIPE_UPDATE_PUBKEY" ] || { echo "the programs were built for another key" >&2; exit 1; }

version=$(date -u -d "@$BUILD" +%Y.%m.%d)
for core in in/linux/core-*.so in/android/core-*.so; do
    platform=$(basename "$core" .so); platform=${platform#core-}
    "$keys/release" sign "$core" --platform "$platform" --build "$BUILD" --version "$version" --abi 1 -o feed
done
cp in/linux/pipe-linux-x86_64.tar.gz in/linux/install.sh feed/
if [ -f in/android/pipe.apk ]; then
    apksigner=$(ls "$ANDROID_HOME"/build-tools/*/apksigner | sort -V | tail -1)
    "$apksigner" sign --ks "$keys/android.keystore" --ks-pass env:KEYSTORE_PASS --out feed/pipe-android.apk in/android/pipe.apk
fi
rm -f feed/*.idsig
(cd feed && sha256sum -- * > ../SHA256SUMS && mv ../SHA256SUMS .)
chmod 644 feed/*
# A draft first: the release becomes the latest one only when every file is there.
gh release create "$TAG" --draft --verify-tag --generate-notes --title "pipe $version" feed/*
gh release edit "$TAG" --draft=false --latest
