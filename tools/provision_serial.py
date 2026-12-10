#!/usr/bin/env python3
"""Configure a SENNSE node over USB with the serial provisioning protocol.

Reference host for docs/specs/serial-provisioning.md (firmware 0.1.2 and later).
The configuration comes from a JSON file with the keys of data/config.json; the
Wi-Fi password is asked on the terminal (never echoed, never written to disk)
unless the file already has one. Secrets are never printed.

    python3 tools/provision_serial.py --port /dev/cu.usbserial-0001 --config node.json
    python3 tools/provision_serial.py --port COM5 --hello      # identity only

Requires pyserial (installed with PlatformIO).
"""
import argparse
import getpass
import json
import sys
import time

import serial

PREFIX = "SENNSE-PROV "


def reset(link):
    """Resets the ESP32 (EN through RTS) so that the start-up window opens."""
    link.reset_input_buffer()
    link.rts = True
    time.sleep(0.1)
    link.rts = False


def open_port(port):
    link = serial.Serial()
    link.port = port
    link.baudrate = 115200
    link.timeout = 0.1
    link.dtr = False
    link.rts = False
    link.open()
    reset(link)
    return link


def read_reply(link, buffer, deadline):
    """Returns (reply, buffer): the next SENNSE-PROV line, or None at the deadline."""
    while time.time() < deadline:
        buffer += link.read(512)
        while b"\n" in buffer:
            line, buffer = buffer.split(b"\n", 1)
            text = line.decode("utf-8", "replace").strip()
            if text.startswith(PREFIX):
                return text[len(PREFIX):], buffer
    return None, buffer


def hello(link):
    buffer = b""
    end = time.time() + 10
    while time.time() < end:
        link.write(b"SENNSE?\n")
        reply, buffer = read_reply(link, buffer, time.time() + 0.2)
        if reply and reply.startswith("HELLO "):
            return json.loads(reply[len("HELLO "):])
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", required=True, help="serial port of the node")
    parser.add_argument("--config", help="JSON file with the configuration")
    parser.add_argument("--hello", action="store_true", help="only read the node's identity")
    parser.add_argument("--clear-queue", action="store_true", help="discard the samples still queued")
    parser.add_argument("--yes", action="store_true", help="do not ask for confirmation")
    args = parser.parse_args()

    link = open_port(args.port)
    try:
        identity = hello(link)
        if identity is None:
            sys.exit("No answer: the firmware may be older than 0.1.2, or the port is wrong.")
        print("Node: " + ", ".join(f"{k}={v}" for k, v in identity.items()))
        if args.hello:
            return
        if not args.config:
            sys.exit("--config is required to write a configuration")
        with open(args.config, encoding="utf-8") as handle:
            config = json.load(handle)
        if config.get("wifiSSID") and not config.get("wifiPassword"):
            config["wifiPassword"] = getpass.getpass(f"Wi-Fi password for {config['wifiSSID']}: ")
        if args.clear_queue:
            config["clearQueue"] = True
        hidden = ("wifiPassword", "thingsBoardToken", "loraAppKey", "wifiCaPem")
        shown = {k: v for k, v in config.items() if k not in hidden}
        print("Configuration (secrets not shown): " + json.dumps(shown))
        if not args.yes and input("Write it to the node? [y/N] ").strip().lower() != "y":
            sys.exit("Cancelled")
        # The window has closed while waiting for the user: open it again.
        reset(link)
        if hello(link) is None:
            sys.exit("The node no longer answers")
        line = "SENNSE-CONFIG " + json.dumps(config, separators=(",", ":")) + "\n"
        link.write(line.encode("utf-8"))
        buffer = b""
        deadline = time.time() + 10
        reply, buffer = read_reply(link, buffer, deadline)
        while reply is not None and reply.startswith("HELLO "):
            reply, buffer = read_reply(link, buffer, deadline)  # answers to earlier SENNSE?
        if reply == "OK":
            print("Configuration saved; the node is restarting.")
        else:
            sys.exit(f"Node replied: {reply or 'nothing'}")
    finally:
        link.close()


if __name__ == "__main__":
    main()
