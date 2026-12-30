#!/bin/sh
# Install the built binaries and UI assets for the current user.
set -eu
cd "$(dirname "$0")/.."
BIN="${HOME}/.local/bin"
DATA="${XDG_DATA_HOME:-$HOME/.local/share}/blood-donor"
mkdir -p "$BIN" "$DATA/assets"
cp dist/donor dist/donor-cli "$BIN/"
cp assets/BloodMono.ttf assets/LICENSE-Blood-Mono.txt assets/LICENSE-Blood-Icons.txt assets/NOTICE-Blood-Icons.txt "$DATA/assets/"
"$PWD/scripts/install-desktop.sh" "$BIN/donor"
echo "installed donor and donor-cli into $BIN"
echo "Blood Mono and icon licenses copied to $DATA/assets"
