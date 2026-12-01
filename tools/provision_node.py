#!/usr/bin/env python3
"""Bench provisioning of a SENNSE node over USB (WPA2-Enterprise + ThingsBoard).

Writes /config.json to the node's SPIFFS partition, so that the node starts
configured without the setup portal. The Wi-Fi account comes from
local/eap_probe_credentials.h (git-ignored); the password is never printed and
the generated configuration lives only in a temporary directory.

    python3 tools/provision_node.py --port /dev/cu.usbserial-110 \
        --server 192.0.2.10 --token <device token> [--account 1]
        [--tls] [--mqtt-ca dev_ca.pem]

--tls selects MQTT over TLS (default port 8884). --mqtt-ca installs a custom CA
(PEM) for the TLS server, e.g. the self-signed CA of a development server; it is
trusted in addition to the built-in Let's Encrypt roots.

The SPIFFS image replaces the whole partition, including a CA certificate
saved from the portal.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CREDENTIALS = os.path.join(PROJECT, "local", "eap_probe_credentials.h")


def read_defines(path):
    values = {}
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            match = re.match(r'\s*#define\s+(\w+)\s+"((?:[^"\\]|\\.)*)"', line)
            if match:
                values[match.group(1)] = bytes(match.group(2), "utf-8").decode("unicode_escape")
    return values


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", required=True, help="serial port of the node")
    parser.add_argument("--server", required=True, help="ThingsBoard host")
    parser.add_argument("--mqtt-port", type=int, default=None,
                        help="MQTT port (default 1883, or 8884 with --tls)")
    parser.add_argument("--tls", action="store_true", help="MQTT over TLS")
    parser.add_argument("--mqtt-ca", help="custom CA certificate (PEM) for the TLS server")
    parser.add_argument("--token", required=True, help="ThingsBoard device token")
    parser.add_argument("--account", type=int, default=1, choices=(1, 2))
    parser.add_argument("--send-every", type=int, default=2, help="cycles between transmissions")
    parser.add_argument("--pio", default=os.path.expanduser("~/.platformio/penv/bin/pio"))
    args = parser.parse_args()
    if args.mqtt_port is None:
        args.mqtt_port = 8884 if args.tls else 1883
    mqtt_ca = None
    if args.mqtt_ca:
        with open(args.mqtt_ca, encoding="ascii") as handle:
            mqtt_ca = handle.read().strip() + "\n"
        if "-----BEGIN CERTIFICATE-----" not in mqtt_ca or len(mqtt_ca) > 4096:
            sys.exit("--mqtt-ca: not a PEM certificate or larger than 4 KB")

    defines = read_defines(CREDENTIALS)
    ssid = defines.get("EAP_PROBE_SSID", "")
    user = defines.get(f"EAP_PROBE_USER_{args.account}", "")
    password = defines.get(f"EAP_PROBE_PASS_{args.account}", "")
    if not ssid or not user or not password:
        sys.exit(f"Account {args.account} is not filled in {CREDENTIALS}")

    config = {
        "onboardingCompleted": True,
        "wifiSSID": ssid,
        "wifiPassword": password,
        "wifiAuthMode": "peap",
        "wifiEapIdentity": "",
        "wifiEapUsername": user,
        "staticIP": "0.0.0.0",
        "thingsBoardToken": args.token,
        "thingsBoardServer": args.server,
        "thingsBoardPort": args.mqtt_port,
        "thingsBoardTls": args.tls,
        "loraEnabled": False,
        "connectionPriority": True,
        "externalSensorsEnabled": False,
        "dataSendEvery": args.send_every,
    }

    with tempfile.TemporaryDirectory() as data_dir:
        with open(os.path.join(data_dir, "config.json"), "w", encoding="utf-8") as handle:
            json.dump(config, handle)
        if mqtt_ca:
            with open(os.path.join(data_dir, "mqtt_ca.pem"), "w", encoding="ascii") as handle:
                handle.write(mqtt_ca)
        env = dict(os.environ, PLATFORMIO_DATA_DIR=data_dir)
        result = subprocess.run(
            [args.pio, "run", "-e", "esp32_wroom", "-t", "uploadfs", "--upload-port", args.port],
            cwd=PROJECT, env=env, capture_output=True, text=True)
        # The image built by PlatformIO contains the password: remove it.
        image = os.path.join(PROJECT, ".pio", "build", "esp32_wroom", "spiffs.bin")
        if os.path.exists(image):
            os.remove(image)

    if result.returncode != 0:
        sys.stdout.write(result.stdout[-1500:])
        sys.exit("SPIFFS upload FAILED")
    print(f"Provisioned {args.port}: SSID '{ssid}', PEAP user '{user}', password {len(password)} bytes, "
          f"server {args.server}:{args.mqtt_port} ({'TLS' if args.tls else 'plain MQTT'}"
          f"{', custom CA' if mqtt_ca else ''}), send every {args.send_every} cycle(s)")


if __name__ == "__main__":
    main()
