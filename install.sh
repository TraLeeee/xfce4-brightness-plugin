#!/bin/bash
# Install the Brightness panel plugin. Run as your own user; it asks for sudo itself.
#   ./install.sh            install or update; you add the icon to a panel yourself
#   ./install.sh --remove   delete the files (ddcutil stays installed)
set -euo pipefail
cd "$(dirname "$0")"
LIB=/usr/lib/xfce4/panel/plugins/libbrightness.so
DESK=/usr/share/xfce4/panel/plugins/brightness.desktop

[ "$EUID" -ne 0 ] || { echo "Run this without sudo."; exit 1; }

# The panel runs the plugin in a process of its own.
on_panel() { pgrep -u "$EUID" -f '/wrapper-2\.0 [^ ]*/libbrightness\.so ' >/dev/null; }

if [ "${1:-}" = --remove ]; then
    if on_panel; then
        echo "The icon is still on a panel. Right-click it, choose Remove, then run this again."; exit 1
    fi
    sudo rm -f "$LIB" "$DESK"
    echo "Removed."
    exit 0
fi

make -s libbrightness.so
sudo pacman -S --needed ddcutil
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
    xfce4-panel -r               # load the new version
    echo "Updated, and restarted the panel."
else
    echo "Installed. To add the icon: right-click a panel, Panel > Add New Items..., Brightness."
fi
