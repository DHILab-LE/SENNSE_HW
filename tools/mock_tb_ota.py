#!/usr/bin/env python3
"""Minimal ThingsBoard stand-in for testing SENNSE OTA over MQTT on the LAN.

It is a tiny MQTT 3.1.1 server (no external packages) that speaks only the
parts of the ThingsBoard device API the firmware uses:
  - shared attribute requests  v1/devices/me/attributes/request/<id>
    -> answered with the fw_* attributes of the image passed on the command line
  - firmware chunk requests    v2/fw/request/<id>/chunk/<n>
    -> answered with the bytes of chunk n on v2/fw/response/<id>/chunk/<n>
  - telemetry/attributes published by the device are only printed.
Any access token is accepted.

Usage: python3 tools/mock_tb_ota.py firmware.bin --title SENNSE --version 0.0.3
"""

import argparse
import asyncio
import hashlib
import json
import time


def log(msg):
    print(time.strftime("[%H:%M:%S] ") + msg, flush=True)


def encode_len(n):
    out = bytearray()
    while True:
        b = n % 128
        n //= 128
        if n:
            b |= 0x80
        out.append(b)
        if not n:
            return bytes(out)


def mqtt_str(s):
    b = s.encode()
    return len(b).to_bytes(2, "big") + b


def publish_packet(topic, payload):
    body = mqtt_str(topic) + payload
    return bytes([0x30]) + encode_len(len(body)) + body


class Firmware:
    def __init__(self, path, title, version):
        with open(path, "rb") as f:
            self.data = f.read()
        self.title = title
        self.version = version
        self.sha256 = hashlib.sha256(self.data).hexdigest()

    def attributes(self):
        return {
            "fw_title": self.title,
            "fw_version": self.version,
            "fw_size": len(self.data),
            "fw_checksum": self.sha256,
            "fw_checksum_algorithm": "SHA256",
        }


async def read_packet(reader):
    header = await reader.readexactly(1)
    mult, length = 1, 0
    while True:
        b = (await reader.readexactly(1))[0]
        length += (b & 0x7F) * mult
        if not b & 0x80:
            break
        mult *= 128
    body = await reader.readexactly(length) if length else b""
    return header[0], body


def make_handler(fw):
    async def handle(reader, writer):
        peer = writer.get_extra_info("peername")
        log(f"Client connected from {peer[0]}")
        sent_chunks = 0
        try:
            while True:
                first, body = await read_packet(reader)
                ptype = first >> 4
                if ptype == 1:  # CONNECT
                    writer.write(b"\x20\x02\x00\x00")
                    log("CONNECT -> CONNACK accepted")
                elif ptype == 8:  # SUBSCRIBE
                    pid = body[:2]
                    i, topics = 2, []
                    while i < len(body):
                        n = int.from_bytes(body[i:i + 2], "big")
                        topics.append(body[i + 2:i + 2 + n].decode())
                        i += 2 + n + 1
                    writer.write(bytes([0x90]) + encode_len(2 + len(topics)) + pid + b"\x00" * len(topics))
                    log("SUBSCRIBE " + ", ".join(topics))
                elif ptype == 10:  # UNSUBSCRIBE
                    writer.write(b"\xb0\x02" + body[:2])
                elif ptype == 3:  # PUBLISH
                    qos = (first >> 1) & 0x03
                    n = int.from_bytes(body[:2], "big")
                    topic = body[2:2 + n].decode()
                    i = 2 + n
                    if qos:
                        writer.write(b"\x40\x02" + body[i:i + 2])
                        i += 2
                    payload = body[i:]
                    if topic.startswith("v1/devices/me/attributes/request/"):
                        req_id = topic.rsplit("/", 1)[1]
                        try:
                            keys = json.loads(payload).get("sharedKeys", "")
                        except ValueError:
                            keys = ""
                        wanted = [k for k in keys.split(",") if k]
                        attrs = fw.attributes()
                        shared = {k: attrs[k] for k in wanted if k in attrs}
                        resp = json.dumps({"shared": shared}).encode()
                        writer.write(publish_packet("v1/devices/me/attributes/response/" + req_id, resp))
                        log(f"Attribute request {req_id} ({','.join(wanted)}) -> {len(shared)} fw keys")
                    elif topic.startswith("v2/fw/request/"):
                        parts = topic.split("/")
                        req_id, chunk = parts[3], int(parts[5])
                        size = int(payload.decode() or 0) or 4096
                        data = fw.data[chunk * size:(chunk + 1) * size]
                        writer.write(publish_packet(f"v2/fw/response/{req_id}/chunk/{chunk}", data))
                        sent_chunks += 1
                        total = (len(fw.data) + size - 1) // size
                        if chunk == 0 or chunk == total - 1 or chunk % 50 == 0:
                            log(f"Chunk {chunk + 1}/{total} ({len(data)} bytes)")
                    else:
                        text = payload[:300].decode(errors="replace")
                        log(f"PUBLISH {topic}: {text}")
                elif ptype == 12:  # PINGREQ
                    writer.write(b"\xd0\x00")
                elif ptype == 14:  # DISCONNECT
                    log("DISCONNECT")
                    break
                await writer.drain()
        except (asyncio.IncompleteReadError, ConnectionError):
            pass
        finally:
            log(f"Client closed ({sent_chunks} chunks sent)")
            writer.close()
    return handle


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("firmware")
    ap.add_argument("--title", default="SENNSE")
    ap.add_argument("--version", required=True)
    ap.add_argument("--port", type=int, default=1883)
    args = ap.parse_args()
    fw = Firmware(args.firmware, args.title, args.version)
    log(f"Serving {args.title} {args.version}: {len(fw.data)} bytes, SHA256 {fw.sha256[:16]}...")
    server = await asyncio.start_server(make_handler(fw), "0.0.0.0", args.port)
    log(f"Listening on port {args.port}")
    async with server:
        await server.serve_forever()


if __name__ == "__main__":
    asyncio.run(main())
