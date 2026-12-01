#!/bin/bash
# Builds the Wi-Fi Enterprise probe in a temporary copy of the sources and,
# with a serial port as second argument, uploads it.
#
#   tools/wifi_eap_probe/build.sh <work-dir> [serial-port]
#
# The credentials come from local/eap_probe_credentials.h (git-ignored). The
# resulting image contains them: it stays in <work-dir> and must never be
# distributed or published as an OTA package. Reload the normal firmware
# afterwards with "pio run -e esp32_wroom -t upload".
set -euo pipefail

PROJECT="$(cd "$(dirname "$0")/../.." && pwd)"
WORK="${1:?work directory}"
PORT="${2:-}"
PIO="${PIO:-$HOME/.platformio/penv/bin/pio}"

rm -rf "$WORK"
mkdir -p "$WORK"
cp -R "$PROJECT/src" "$PROJECT/include" "$PROJECT/platformio.ini" "$PROJECT/partitions_sennse.csv" "$WORK/"
cp "$PROJECT/tools/wifi_eap_probe/wifi_eap_probe.cpp" "$WORK/src/"
cp "$PROJECT/local/eap_probe_credentials.h" "$WORK/src/include/"

# The probe replaces the application: it runs first in setup() and never returns.
python3 - "$WORK/src/app/application.cpp" <<'EOF'
import sys
path = sys.argv[1]
text = open(path).read()
marker = "void setup()\n{\n"
assert marker in text
text = text.replace(marker, "void setup()\n{\n    ::runWifiEapProbe();\n", 1)
text = "void runWifiEapProbe();\n" + text
open(path, "w").write(text)
EOF

cd "$WORK"
export PLATFORMIO_BUILD_FLAGS="${EAP_PROBE_FLAGS:-}"
if [ -n "$PORT" ]; then
    "$PIO" run -e esp32_wroom -t upload --upload-port "$PORT"
else
    "$PIO" run -e esp32_wroom
fi
