#!/bin/bash
# Install the Brightness panel plugin on Arch Linux or Debian. Run as your own user; it asks for sudo itself.
#   ./install.sh            install or update; you add the icon to a panel yourself
#   ./install.sh --remove   delete the files (ddcutil stays installed)
set -euo pipefail
cd "$(dirname "$0")"
PLUGIN=xfce4/panel/plugins/libbrightness.so   # below the libdir of the distribution
DESK=/usr/share/xfce4/panel/plugins/brightness.desktop

[ "$EUID" -ne 0 ] || { echo "Run this without sudo."; exit 1; }
command -v sudo >/dev/null || { echo "This script needs sudo. Install it and add your user to the sudo group first."; exit 1; }

# The panel runs the plugin in a process of its own.
on_panel() { pgrep -u "$EUID" -f '/wrapper-2\.0 [^ ]*/libbrightness\.so ' >/dev/null; }

if [ "${1:-}" = --remove ]; then
    if on_panel; then
        echo "The icon is still on a panel. Right-click it, choose Remove, then run this again."; exit 1
    fi
    sudo rm -f "/usr/lib/$PLUGIN" /usr/lib/*-linux-gnu*/"$PLUGIN" "$DESK"
    echo "Removed."
    exit 0
fi

if command -v pacman >/dev/null; then
    sudo pacman -S --needed ddcutil
elif command -v apt-get >/dev/null; then
    sudo apt-get update
    # libxfce4panel-2.0.pc needs libxfce4ui-2, but the -dev package does not depend on it.
    sudo apt-get install --no-install-recommends ddcutil gcc libc6-dev make pkg-config \
        libxfce4panel-2.0-dev libxfce4ui-2-dev libxfconf-0-dev libgtk-3-dev libxrandr-dev
else
    echo "Only pacman and apt are supported. See 'Other distributions' in README.md."; exit 1
fi
make -s libbrightness.so
LIB=$(pkg-config --variable=libdir libxfce4panel-2.0)/$PLUGIN
sudo modprobe i2c-dev            # later boots: /usr/lib/modules-load.d/ddcutil.conf
sudo udevadm control --reload
sudo udevadm trigger --subsystem-match=i2c-dev --action=add
sudo udevadm settle
sudo install -Dm755 libbrightness.so "$LIB"
sudo install -Dm644 brightness.desktop "$DESK"

echo; echo "Monitor check:"
for c in /sys/class/drm/card*-*; do
    [ "$(cat "$c/status")" = connected ] || continue
    bus=$(basename "$(readlink "$c/ddc" || true)"); bus=${bus#i2c-}
    [ -n "$bus" ] || { echo "  ${c##*/}: no DDC/CI bus"; continue; }
    echo "  ${c##*/} (i2c-$bus): $(ddcutil --bus "$bus" --terse getvcp 10 2>&1 | tail -1 || true)"
done
echo "'VCP 10 C <now> <max>' means that brightness control works."

echo
if on_panel; then
    # Load the new version. "xfce4-panel -r" can lose a race: the new panel sees the old one,
    # quits, and none is left.
    xfce4-panel -r; sleep 3
    pgrep -u "$EUID" -x xfce4-panel >/dev/null || setsid -f xfce4-panel </dev/null >/dev/null 2>&1
    echo "Updated, and restarted the panel."
else
    echo "Installed. To add the icon: right-click a panel, Panel > Add New Items..., Brightness."
fi
