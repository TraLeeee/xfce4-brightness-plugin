#!/bin/bash
# Install the Brightness panel plugin from source. Run as your own user; it asks for sudo itself.
#   ./install.sh            install or update; you add the icon to a panel yourself
#   ./install.sh --deps     only install the packages that the build and the plugin need
#   ./install.sh --remove   delete the files (ddcutil stays installed)
set -euo pipefail
cd "$(dirname "$0")"

# Root has no need for sudo, and a container has none.
as_root() { if [ "$EUID" -eq 0 ]; then "$@"; else sudo "$@"; fi; }

# The one part that differs between distributions: the names of the packages.
install_deps() {
    local yes=; [ -t 0 ] || yes=-y           # nobody there to answer a question
    if command -v pacman >/dev/null; then
        [ -t 0 ] || yes=--noconfirm
        as_root pacman -S --needed $yes gcc make pkgconf xfce4-panel xfconf gtk3 libxrandr ddcutil
    elif command -v apt-get >/dev/null; then
        as_root apt-get update
        # libxfce4ui: the panel's development package needs it, and does not always say so.
        as_root apt-get install $yes gcc make pkg-config libxfce4panel-2.0-dev libxfce4ui-2-dev \
            libxfconf-0-dev libgtk-3-dev libxrandr-dev ddcutil
    elif command -v dnf >/dev/null; then
        as_root dnf install $yes gcc make pkgconf-pkg-config 'pkgconfig(libxfce4panel-2.0)' \
            'pkgconfig(libxfconf-0)' 'pkgconfig(gtk+-3.0)' 'pkgconfig(xrandr)' ddcutil
    elif command -v zypper >/dev/null; then
        [ -t 0 ] || yes=--non-interactive
        as_root zypper $yes install gcc make pkg-config 'pkgconfig(libxfce4panel-2.0)' \
            'pkgconfig(libxfconf-0)' 'pkgconfig(gtk+-3.0)' 'pkgconfig(xrandr)' ddcutil
    elif command -v apk >/dev/null; then
        as_root apk add gcc musl-dev make pkgconf xfce4-panel-dev xfconf-dev gtk+3.0-dev libxrandr-dev ddcutil
    else
        echo "This script does not know the package manager here. Install these yourself:"
        echo "  a C compiler, make, pkg-config, ddcutil,"
        echo "  and the development files of xfce4-panel, xfconf, GTK 3 and libXrandr."
    fi
}

# ddcutil reaches a monitor through /dev/i2c-N. Its package sets most of that up.
setup_i2c() {
    sudo modprobe i2c-dev
    # Load it at every boot too, unless the kernel has it built in or a package saw to it.
    if ! grep -qsx i2c-dev /etc/modules /etc/modules-load.d/*.conf /usr/lib/modules-load.d/*.conf \
       && ! grep -qs '/i2c-dev\.ko' "/lib/modules/$(uname -r)/modules.builtin"; then
        echo i2c-dev | sudo tee /etc/modules-load.d/i2c-dev.conf >/dev/null
        echo "Created /etc/modules-load.d/i2c-dev.conf, so that i2c-dev is loaded at every boot."
    fi
    sudo udevadm control --reload
    sudo udevadm trigger --subsystem-match=i2c-dev --action=add
    sudo udevadm settle
}

if [ "${1:-}" = --deps ]; then
    install_deps
    exit 0
fi

[ "$EUID" -ne 0 ] || { echo "Run this without sudo."; exit 1; }

# The panel runs the plugin in a process of its own.
on_panel() { pgrep -u "$EUID" -f '/wrapper-2\.0 [^ ]*/libbrightness\.so ' >/dev/null; }

if [ "${1:-}" = --remove ]; then
    if on_panel; then
        echo "The icon is still on a panel. Right-click it, choose Remove, then run this again."; exit 1
    fi
    sudo make -s uninstall
    echo "Removed."
    exit 0
fi

install_deps
make -s
sudo make -s install
setup_i2c

echo; echo "Monitor check:"
tools/check-monitors.sh || true

echo
if on_panel; then
    xfce4-panel -r               # load the new version
    echo "Updated, and restarted the panel."
else
    echo "Installed. To add the icon: right-click a panel, Panel > Add New Items..., Brightness."
fi
