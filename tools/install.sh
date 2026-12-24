#!/bin/sh
# Installs pipe for the current user, without root. Inside the unpacked archive it installs that; alone it fetches
# the latest release first. `install.sh --remove` takes the program away again and keeps your data.
set -eu
REPO=https://github.com/mkalmousli/pipe/releases/latest/download
DATA=${XDG_DATA_HOME:-$HOME/.local/share}
APP=$DATA/pipe-app
BIN=$HOME/.local/bin
MENU=$DATA/applications/pipe.desktop
ICON=$DATA/icons/hicolor/scalable/apps/pipe.svg

if [ "${1:-}" = --remove ]; then
    rm -rf "$APP" "$MENU" "$ICON"
    if [ "$(readlink "$BIN/pipe" 2>/dev/null)" = "$APP/pipe" ]; then rm "$BIN/pipe"; fi
    echo "pipe is removed. Your history and settings are still in $DATA/pipe."
    exit 0
fi

[ "$(uname -s)-$(uname -m)" = Linux-x86_64 ] || { echo "There is no package for $(uname -s) $(uname -m) yet." >&2; exit 1; }
here=$(cd "$(dirname "$0")" 2>/dev/null && pwd || echo /nonexistent)
if [ ! -f "$here/core.so" ] || [ ! -d "$here/runtime" ]; then
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    echo "Fetching the latest release"
    for f in pipe-linux-x86_64.tar.gz SHA256SUMS; do curl -fL --progress-bar --proto '=https' -o "$tmp/$f" "$REPO/$f"; done
    (cd "$tmp" && grep ' pipe-linux-x86_64.tar.gz$' SHA256SUMS | sha256sum -c --quiet -)
    tar -xzf "$tmp/pipe-linux-x86_64.tar.gz" -C "$tmp"
    here=$tmp/pipe
fi

mkdir -p "$DATA" "$BIN" "$(dirname "$MENU")" "$(dirname "$ICON")"
# Copied beside the old one, then exchanged, so a broken copy never replaces a working install.
rm -rf "$APP.new" "$APP.old"
cp -R "$here" "$APP.new"
if [ -d "$APP" ]; then mv "$APP" "$APP.old"; fi
mv "$APP.new" "$APP"
rm -rf "$APP.old"
ln -sfn "$APP/pipe" "$BIN/pipe"
cp "$APP/pipe.svg" "$ICON"
cat > "$MENU" <<DESKTOP
[Desktop Entry]
Type=Application
Name=pipe
Comment=Watch videos
Exec="$APP/pipe" %u
Icon=pipe
Terminal=false
Categories=AudioVideo;Video;Player;
StartupWMClass=pipe
DESKTOP
echo "pipe is installed. Start it from the menu or with: $BIN/pipe"
