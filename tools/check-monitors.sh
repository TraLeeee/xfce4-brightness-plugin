#!/bin/bash
# Ask every connected monitor for its brightness, the way the plugin does, and say what is in
# the way if one cannot be asked. Changes nothing and needs no root.
command -v ddcutil >/dev/null || { echo "  ddcutil is not installed."; exit 1; }

found=no
for c in /sys/class/drm/card*-*; do
    [ "$(cat "$c/status" 2>/dev/null)" = connected ] || continue
    found=yes
    name=${c##*/}
    # The connector links to its bus, or the bus is a directory inside it.
    bus=$(readlink "$c/ddc" || ls -d "$c"/i2c-* 2>/dev/null | head -n 1)
    bus=${bus##*i2c-}
    dev=/dev/i2c-$bus
    if [ -z "$bus" ]; then
        echo "  $name: the kernel shows no I2C bus. The plugin lets ddcutil look for the monitor; try: ddcutil detect"
    elif [ ! -e "$dev" ]; then
        echo "  $name: $dev is missing. Load the kernel module: sudo modprobe i2c-dev"
    elif [ ! -r "$dev" ] || [ ! -w "$dev" ]; then
        group=$(stat -c %G "$dev")
        echo "  $name: no permission for $dev. Log out and in again."
        if [ "$group" != root ]; then
            echo "      If that does not help: sudo usermod -aG $group $USER, then log out and in."
        else
            echo "      If that does not help, the udev rule of ddcutil is missing."
        fi
    else
        echo "  $name (i2c-$bus): $(ddcutil --bus "$bus" --terse getvcp 10 2>&1 | tail -n 1)"
    fi
done
[ $found = yes ] || echo "  The kernel shows no connected monitor in /sys/class/drm."
echo "'VCP 10 C <now> <max>' means that brightness control works."
