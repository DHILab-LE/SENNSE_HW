#!/bin/bash
# Builds the battery-presence probe in a temporary copy of the sources and,
# with a serial port as second argument, uploads it (application only: the
# node keeps its configuration). Reload the firmware afterwards with
# "pio run -e esp32_wroom -t upload --upload-port <port>".
#
#   tools/battery_probe/build.sh <work-dir> [serial-port]
set -euo pipefail

PROJECT="$(cd "$(dirname "$0")/../.." && pwd)"
WORK="${1:?work directory}"
PORT="${2:-}"
PIO="${PIO:-$HOME/.platformio/penv/bin/pio}"

if [ ! -d "$WORK/src" ]; then
    mkdir -p "$WORK"
    cp -R "$PROJECT/src" "$PROJECT/include" "$PROJECT/platformio.ini" "$PROJECT/partitions_sennse.csv" "$WORK/"
    printf '\n#include <esp_mac.h>\n' >> "$WORK/src/core/sensors.cpp"
    cat "$PROJECT/tools/battery_probe/battery_probe.inc" >> "$WORK/src/core/sensors.cpp"
    # Runs after setup(): board, sensors, gauge and charger are initialized.
    python3 - "$WORK/src/app/application.cpp" <<'PY'
import sys
path = sys.argv[1]
text = open(path).read()
marker = "void loop()\n{\n"
assert marker in text
text = text.replace(marker, "void loop()\n{\n    ::runBatteryProbe();\n", 1)
text = "void runBatteryProbe();\n" + text
open(path, "w").write(text)
PY
fi

cd "$WORK"
if [ -n "$PORT" ]; then
    "$PIO" run -e esp32_wroom -t upload --upload-port "$PORT"
else
    "$PIO" run -e esp32_wroom
fi
