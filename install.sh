#!/bin/bash
# Install the Brightness panel plugin. Run as your own user inside XFCE; it asks for sudo itself.
#   ./install.sh            install, and put the icon on panel 1, left of the clock
#   ./install.sh --remove   take it off the panel and delete the files (ddcutil stays installed)
set -euo pipefail
cd "$(dirname "$0")"
LIB=/usr/lib/xfce4/panel/plugins/libbrightness.so
DESK=/usr/share/xfce4/panel/plugins/brightness.desktop
Q=(xfconf-query -c xfce4-panel)

[ "$EUID" -ne 0 ] || { echo "Run this without sudo."; exit 1; }
"${Q[@]}" -p /panels/panel-1/plugin-ids >/dev/null || { echo "Run this inside the XFCE session."; exit 1; }

ids()       { "${Q[@]}" -p /panels/panel-1/plugin-ids | grep -E '^[0-9]+$'; }
type_of()   { "${Q[@]}" -p "/plugins/plugin-$1" 2>/dev/null || true; }
write_ids() { local a=() i; for i in "$@"; do a+=(-t int -s "$i"); done
              "${Q[@]}" -p /panels/panel-1/plugin-ids -a "${a[@]}"; }

mapfile -t old < <(ids)
[ "${#old[@]}" -gt 0 ] || { echo "Cannot read the plugin list of panel 1."; exit 1; }
mine=""; for i in "${old[@]}"; do [ "$(type_of "$i")" = brightness ] && mine=$i; done

if [ "${1:-}" = --remove ]; then
    if [ -n "$mine" ]; then
        new=(); for i in "${old[@]}"; do [ "$i" = "$mine" ] || new+=("$i"); done
        write_ids "${new[@]}"
        xfce4-panel -r; sleep 2
        "${Q[@]}" -p "/plugins/plugin-$mine" -r -R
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

if [ -z "$mine" ]; then
    backup="panel-1-ids.$(date +%Y%m%d-%H%M%S).bak"
    echo "${old[*]}" > "$backup"
    # Next id that no plugin uses, also counting plugins that are off the panel.
    mine=$(( $("${Q[@]}" -l | sed -nE 's|^/plugins/plugin-([0-9]+).*|\1|p' | sort -n | tail -1) + 1 ))
    "${Q[@]}" -p "/plugins/plugin-$mine" -n -t string -s brightness
    # In front of the clock, and of the separator just before the clock.
    pos=${#old[@]}
    for n in "${!old[@]}"; do [ "$(type_of "${old[n]}")" = clock ] && pos=$n; done
    if [ "$pos" -gt 0 ] && [ "$pos" -lt "${#old[@]}" ] && [ "$(type_of "${old[pos-1]}")" = separator ]; then
        pos=$((pos - 1))
    fi
    write_ids "${old[@]:0:pos}" "$mine" "${old[@]:pos}"
    echo "Panel 1: ${old[*]}  ->  $(ids | xargs)   (old list saved in $backup)"
fi
xfce4-panel -r

echo; echo "Monitor check:"
for c in /sys/class/drm/card*-*; do
    [ "$(cat "$c/status")" = connected ] || continue
    bus=$(basename "$(readlink "$c/ddc" || true)"); bus=${bus#i2c-}
    [ -n "$bus" ] || { echo "  ${c##*/}: no DDC/CI bus"; continue; }
    echo "  ${c##*/} (i2c-$bus): $(ddcutil --bus "$bus" --terse getvcp 10 2>&1 | tail -1 || true)"
done
echo "'VCP 10 C <now> <max>' means that brightness control works."
