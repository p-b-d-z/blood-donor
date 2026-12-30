#!/bin/sh
# Install the Blood Donor icon theme files, desktop launcher and custom binary icon.
# Usage: scripts/install-desktop.sh [path-to-donor]
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
data="${XDG_DATA_HOME:-$HOME/.local/share}"
exe="${1:-$root/dist/donor}"

case "$exe" in
    /*) ;;
    *) exe="$(CDPATH= cd -- "$(dirname -- "$exe")" && pwd)/$(basename -- "$exe")" ;;
esac

if [ ! -x "$exe" ]; then
    echo "error: executable not found: $exe (build with scripts/build.sh first)" >&2
    exit 1
fi

mkdir -p "$data/icons/hicolor" "$data/applications"
icons_changed=0
for rel in $(cd "$root/assets/icons/hicolor" && find . -type f | sort); do
    if ! cmp -s "$root/assets/icons/hicolor/$rel" "$data/icons/hicolor/$rel"; then
        icons_changed=1
        break
    fi
done
if [ ! -f "$data/applications/blood-donor.desktop" ]; then
    icons_changed=1
fi
cp -R "$root/assets/icons/hicolor/." "$data/icons/hicolor/"

escaped=$(printf '%s' "$exe" | sed 's/\\/\\\\/g; s/"/\\"/g')
desktop="$data/applications/blood-donor.desktop"
cat > "$desktop" <<EOF
[Desktop Entry]
Type=Application
Version=1.0
Name=Blood Donor
Comment=Encrypted incremental backups, sync and restore
Exec="$escaped"
TryExec=$exe
Icon=blood-donor
Terminal=false
Categories=Utility;Archiving;
StartupNotify=true
StartupWMClass=Donor
EOF
chmod 644 "$desktop"

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$data/applications" >/dev/null 2>&1 || true
fi
if [ -f "$data/icons/hicolor/index.theme" ] && command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t "$data/icons/hicolor" >/dev/null 2>&1 || true
fi

# Best-effort custom icon for the executable itself in file managers that honor GVfs metadata.
if command -v gio >/dev/null 2>&1; then
    icon_uri="file://$data/icons/hicolor/256x256/apps/blood-donor.png"
    gio set "$exe" metadata::custom-icon "$icon_uri" >/dev/null 2>&1 || true
    cli="$(dirname -- "$exe")/donor-cli"
    if [ -x "$cli" ]; then
        gio set "$cli" metadata::custom-icon "$icon_uri" >/dev/null 2>&1 || true
    fi
fi

# GNOME Shell keeps its own icon-theme listing in memory and only rescans after
# a theme change or shell restart. Toggle the theme briefly so a newly installed
# icon appears in the dock and tray without logging out.
refresh_shell_icon_theme() {
    command -v gsettings >/dev/null 2>&1 || return 0
    pgrep -x gnome-shell >/dev/null 2>&1 || return 0
    current=$(gsettings get org.gnome.desktop.interface icon-theme 2>/dev/null | sed "s/^'//; s/'$//")
    [ -n "$current" ] || return 0
    alternate=Adwaita
    if [ "$current" = "Adwaita" ]; then
        alternate=HighContrast
    fi
    gsettings set org.gnome.desktop.interface icon-theme "$alternate" >/dev/null 2>&1 || return 0
    sleep 0.2
    gsettings set org.gnome.desktop.interface icon-theme "$current" >/dev/null 2>&1 || true
}
if [ "$icons_changed" -eq 1 ]; then
    refresh_shell_icon_theme
fi

echo "installed $desktop"
echo "installed icons in $data/icons/hicolor"
