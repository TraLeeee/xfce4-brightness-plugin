#!/bin/bash
# All tests. The last one loads the plugin in a window, with a fake ddcutil: the screen colour
# changes for a few seconds, and two monitors on buses 6 and 11 are expected. Usage: run.sh OUTDIR
[ -n "${1:-}" ] || { echo "Usage: $0 OUTDIR"; exit 1; }
cd "$(dirname "$0")/.." && make -s libbrightness.so tests/unit tests/harness tests/schedule || exit 1
export LANGUAGE=C        # the tests look for the English texts
./tests/unit || exit 1
./tests/schedule || exit 1
export FAKE_DIR=$1 BRIGHTNESS_DDCUTIL=$PWD/tests/fake-ddcutil
mkdir -p "$1"; echo 70 > "$1/bus6"; echo 40 > "$1/bus11"; : > "$1/log"
xfconf-query -c xfce4-panel -p /plugins/plugin-9999 -r -R 2>/dev/null
timeout 60 ./tests/harness ./libbrightness.so "$1"; code=$?
xfconf-query -c xfce4-panel -p /plugins/plugin-9999 -r -R 2>/dev/null
echo "ddcutil calls: $(wc -l < "$1/log")"
exit $code
