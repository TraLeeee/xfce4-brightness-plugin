#!/bin/bash
# Build the plugin on other distributions and run `make check` there, each in a container.
# It installs the packages with install.sh --deps, so it tests those lists too.
# Needs podman or docker, and downloads one image per distribution.
#   tests/distros.sh                       all of the list below
#   tests/distros.sh debian:12 fedora      only these images
cd "$(dirname "$0")/.." || exit 1
engine=$(command -v podman || command -v docker) || { echo "Needs podman or docker."; exit 1; }
images=("$@")
[ ${#images[@]} -gt 0 ] || images=(archlinux debian:12 debian:13 ubuntu:22.04 ubuntu:24.04 ubuntu:26.04 fedora opensuse/tumbleweed alpine)

# Runs in the container, as root. The sources are in /src, read-only.
steps='
set -e
export DEBIAN_FRONTEND=noninteractive
if command -v pacman >/dev/null; then pacman -Syu --noconfirm >/dev/null; fi   # a new image has no package lists
if command -v apk >/dev/null; then apk add --quiet bash; fi
mkdir /build && cd /build
cp -r /src/src /src/tests /src/tools /src/po /src/Makefile /src/install.sh /src/brightness.desktop .
rm -f tests/unit tests/harness tests/schedule
./install.sh --deps >/tmp/deps.log 2>&1 || { tail -n 30 /tmp/deps.log; exit 1; }
make -s CFLAGS="-O2 -Werror"
make -s check >/tmp/check.log 2>&1 || { grep -v "^PASS" /tmp/check.log; exit 1; }
make -s DESTDIR=/tmp/root install >/dev/null
echo "xfce4-panel $(pkg-config --modversion libxfce4panel-2.0), $(grep -c "^PASS" /tmp/check.log) checks pass, installs $(cd /tmp/root && find . -name "*.so")"
'

failed=0
for image in "${images[@]}"; do
    if out=$("$engine" run --rm -v "$PWD:/src:ro" "$image" sh -c "$steps" 2>&1); then
        printf '%-22s OK      %s\n' "$image" "$(echo "$out" | tail -n 1)"
    else
        printf '%-22s FAILED\n%s\n' "$image" "$(echo "$out" | tail -n 30 | sed 's/^/    /')"
        failed=1
    fi
done
exit $failed
