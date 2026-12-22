#!/bin/bash
# UI test with a fake ddcutil. The screen colour changes for a few seconds. Usage: run.sh OUTDIR
cd "$(dirname "$0")/.." && make -s libbrightness.so tests/harness tests/schedule || exit 1
./tests/schedule || exit 1
export FAKE_DIR=$1 BRIGHTNESS_DDCUTIL=$PWD/tests/fake-ddcutil
mkdir -p "$1"; echo 70 > "$1/bus6"; echo 40 > "$1/bus11"; : > "$1/log"
xfconf-query -c xfce4-panel -p /plugins/plugin-9999 -r -R 2>/dev/null
timeout 60 ./tests/harness ./libbrightness.so "$1"; code=$?
xfconf-query -c xfce4-panel -p /plugins/plugin-9999 -r -R 2>/dev/null
echo "ddcutil calls: $(wc -l < "$1/log")"
exit $code
