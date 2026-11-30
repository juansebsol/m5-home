#!/usr/bin/env python3
"""Home Deck USB provisioning tool.

Talks to the firmware's line-based JSON protocol over USB serial. Secrets
(Wi-Fi password, device local keys) are read with hidden prompts (or from
environment variables) and sent directly to the device; they are never printed.

Requires pyserial:  python3 -m pip install pyserial

Examples:
  homedeck.py setup                       # Wi-Fi + first device, interactively
  homedeck.py wifi
  homedeck.py add-device --id 4667... --name "Right Lamp" --type light \
      --profile feit-rgbw-v1 --version 3.1 --host 192.168.4.66
  homedeck.py set-key --id 4667...
  homedeck.py list | diag | discover | monitor
  homedeck.py cmd --id 4667... --action power --value false
"""

import argparse
import getpass
import glob
import json
import os
import sys
import time

try:
    import serial  # type: ignore
except ImportError:
    sys.exit("pyserial is required: python3 -m pip install pyserial")

PREFIX = "@HD "


def find_port():
    candidates = sorted(glob.glob("/dev/cu.usbserial-*") + glob.glob("/dev/cu.SLAB_USBtoUART*") +
                        glob.glob("/dev/cu.wchusbserial*") + glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*"))
    if not candidates:
        sys.exit("No USB serial device found. Is Home Deck connected? Use --port to specify.")
    return candidates[0]


class Device:
    def __init__(self, port, verbose=False):
        self.verbose = verbose
        self.s = serial.Serial()
        self.s.port = port
        self.s.baudrate = 115200
        self.s.timeout = 0.2
        self.s.dtr = False  # do not reset the board on open
        self.s.rts = False
        self.s.open()
        time.sleep(2.0)  # opening the port resets the Core2; let it boot
        self.buf = b""
        self.s.write(b"\n")  # terminate any partial line left in the device buffer
        self.s.flush()
        time.sleep(0.05)
        self.s.reset_input_buffer()

    def lines(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            data = self.s.read(4096)
            if data:
                self.buf += data
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                yield line.decode("utf-8", "replace").rstrip("\r")

    def request(self, payload, timeout=6.0, quiet_logs=True):
        self.s.write((json.dumps(payload, separators=(",", ":")) + "\n").encode())
        self.s.flush()
        for line in self.lines(timeout):
            if line.startswith(PREFIX):
                msg = json.loads(line[len(PREFIX):])
                if "event" in msg:
                    continue
                return msg
            if self.verbose or not quiet_logs:
                print("  " + line)
        raise SystemExit("No reply from Home Deck (is the firmware running?)")

    def wait_events(self, timeout, predicate):
        for line in self.lines(timeout):
            if line.startswith(PREFIX):
                msg = json.loads(line[len(PREFIX):])
                if predicate(msg):
                    return msg
            elif self.verbose:
                print("  " + line)
        return None


def secret(prompt, env):
    value = os.environ.get(env)
    if value:
        return value
    return getpass.getpass(prompt)


def check(reply):
    if not reply.get("ok"):
        sys.exit("Error: " + reply.get("error", "unknown"))
    return reply


def cmd_wifi(dev, args):
    ssid = args.ssid or input("Wi-Fi network name (SSID): ").strip()
    password = secret(f"Password for '{ssid}' (hidden): ", "HOMEDECK_WIFI_PASSWORD")
    check(dev.request({"cmd": "wifi.set", "ssid": ssid, "password": password}))
    password = None
    print("Wi-Fi saved. Waiting for connection...")
    for _ in range(20):
        time.sleep(1)
        info = dev.request({"cmd": "hello"})
        if info["wifi"]["connected"]:
            print(f"Connected: {info['wifi']['ip']} ({info['wifi']['rssi']} dBm)")
            return
    print("Not connected yet; check the network name/password (2.4 GHz is required).")


def cmd_add_device(dev, args):
    device = {
        "id": args.id,
        "name": args.name or args.id,
        "type": args.type,
        "driver": "tuya-lan",
        "profile": args.profile,
        "protocolVersion": args.version or "",
        "port": 6668,
    }
    if args.room:
        device["room"] = args.room
    if args.host:
        device["lastKnownIp"] = args.host
    if args.params:
        device["params"] = json.loads(args.params)
    key = secret(f"Local key for {device['name']} (16 chars, hidden): ", "HOMEDECK_LOCAL_KEY")
    if len(key) != 16:
        sys.exit(f"The local key must be exactly 16 characters (got {len(key)}).")
    reply = check(dev.request({"cmd": "device.add", "device": device, "localKey": key}))
    key = None
    print(f"Saved {device['name']} (key stored: {reply.get('hasKey')}). Checking connection...")
    deadline = time.time() + 15
    while time.time() < deadline:
        time.sleep(1.5)
        for d in dev.request({"cmd": "device.list"})["devices"]:
            if d["id"] == args.id:
                st = d["state"]
                if st["connection"] == "online" and st["known"]:
                    print(f"Online. Power={'on' if st['power'] else 'off'}  latency={st['latencyMs']} ms")
                    return
                last = st.get("lastError", "")
    print(f"Not online yet ({last or 'connecting'}). Run 'homedeck.py list' to check again.")


def cmd_set_key(dev, args):
    key = secret("New local key (16 chars, hidden): ", "HOMEDECK_LOCAL_KEY")
    if len(key) != 16:
        sys.exit("The local key must be exactly 16 characters.")
    check(dev.request({"cmd": "device.setKey", "id": args.id, "localKey": key}))
    print("Key updated.")


def cmd_list(dev, args):
    reply = check(dev.request({"cmd": "device.list"}))
    if not reply["devices"]:
        print("No devices configured.")
    for d in reply["devices"]:
        st = d["state"]
        power = ("on" if st["power"] else "off") if st["known"] else "?"
        print(f"{d['name']:<18} {d['id']:<24} v{d['protocolVersion'] or '?':<4} {d['host'] or '-':<15} "
              f"{st['connection']:<11} power={power:<3} bright={st['brightness']:>3}% "
              f"{('key' if d['hasKey'] else 'NO KEY')} {st.get('lastError', '')}")


def cmd_cmd(dev, args):
    value = args.value
    if value in ("true", "on"):
        value = True
    elif value in ("false", "off"):
        value = False
    elif value is not None:
        value = int(value)
    payload = {"cmd": "device.command", "id": args.id, "action": args.action}
    if value is not None:
        payload["value"] = value
    if args.hue is not None:
        payload["hue"] = args.hue
        payload["saturation"] = args.saturation
    reply = check(dev.request(payload))
    token = reply["token"]
    t0 = time.time()
    result = dev.wait_events(8, lambda m: m.get("event") == "result" and m.get("token") == token)
    if result is None:
        print("Sent; no result event yet.")
    elif result["ok"]:
        print(f"Confirmed by device ({(time.time() - t0) * 1000:.0f} ms round trip incl. USB)")
    else:
        sys.exit("Failed: " + result.get("message", ""))


def cmd_discover(dev, args):
    dev.s.write(b'{"cmd":"discover"}\n')
    found = []
    for line in dev.lines(4):
        if line.startswith(PREFIX):
            msg = json.loads(line[len(PREFIX):])
            if msg.get("event") == "discovered":
                found.append(msg)
            elif msg.get("event") == "discovered-end":
                break
    for m in found:
        print(f"{m['id']:<24} {m['ip']:<15} v{m['version']:<4} productKey={m['productKey']}")
    print(f"{len(found)} device(s) seen by Home Deck.")


def cmd_monitor(dev, args):
    dev.request({"cmd": "events", "on": True})
    print("Streaming logs and events (Ctrl-C to stop)...")
    try:
        for line in dev.lines(10 ** 9):
            print(line)
    except KeyboardInterrupt:
        pass


def write_png(path, width, height, rows):
    import struct
    import zlib
    raw = b"".join(b"\x00" + rows[y] for y in range(height))
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def cmd_screenshot(dev, args):
    import base64
    dev.s.write(b'{"cmd":"ui.screenshot"}\n')
    rows, size = {}, None
    for line in dev.lines(60):
        if line.startswith("@HDIMG begin"):
            _, _, w, h = line.split()
            size = (int(w), int(h))
        elif line.startswith("@HDIMG end"):
            break
        elif line.startswith("@HDIMG "):
            _, y, data = line.split(" ", 2)
            bgr = base64.b64decode(data)  # LovyanGFX rgb888_t is stored B,G,R
            rgb = bytearray(len(bgr))
            rgb[0::3], rgb[1::3], rgb[2::3] = bgr[2::3], bgr[1::3], bgr[0::3]
            rows[int(y)] = bytes(rgb)
    if not size or len(rows) != size[1]:
        sys.exit(f"Incomplete screenshot ({len(rows)} rows)")
    write_png(args.out, size[0], size[1], rows)
    print(f"Saved {args.out}")


def cmd_setup(dev, args):
    info = dev.request({"cmd": "hello"})
    print(f"Home Deck {info['version']} on {info['board']} ({info['mac']})")
    if not info["wifi"]["connected"]:
        cmd_wifi(dev, argparse.Namespace(ssid=None))
    else:
        print(f"Wi-Fi already connected to {info['wifi']['ssid']}")
    while input("Add a device now? [y/N] ").strip().lower() == "y":
        ns = argparse.Namespace(
            id=input("Tuya device ID: ").strip(),
            name=input("Name: ").strip(),
            type=input("Type [light/fan/switch] (light): ").strip() or "light",
            profile=input("Profile [feit-rgbw-v1/tuya-fan-generic/tuya-switch-generic] (feit-rgbw-v1): ").strip()
            or "feit-rgbw-v1",
            version=input("Protocol version (blank = auto-detect): ").strip(),
            host=input("IP address (blank = auto-detect): ").strip(),
            room=None, params=None)
        cmd_add_device(dev, ns)


def main():
    ap = argparse.ArgumentParser(description="Home Deck USB provisioning")
    ap.add_argument("--port", help="serial port (auto-detected)")
    ap.add_argument("-v", "--verbose", action="store_true", help="show firmware log lines")
    sub = ap.add_subparsers(dest="command", required=True)
    sub.add_parser("setup")
    p = sub.add_parser("wifi")
    p.add_argument("--ssid")
    p = sub.add_parser("add-device")
    p.add_argument("--id", required=True)
    p.add_argument("--name")
    p.add_argument("--type", default="light", choices=["light", "fan", "switch", "plug"])
    p.add_argument("--profile", default="feit-rgbw-v1")
    p.add_argument("--version", help="Tuya protocol version (3.1/3.3/3.4); blank to auto-detect")
    p.add_argument("--host", help="last known IP; blank to auto-detect")
    p.add_argument("--room")
    p.add_argument("--params", help="profile datapoint mapping as JSON (generic profiles)")
    p = sub.add_parser("set-key")
    p.add_argument("--id", required=True)
    p = sub.add_parser("remove")
    p.add_argument("--id", required=True)
    sub.add_parser("list")
    sub.add_parser("diag")
    sub.add_parser("discover")
    sub.add_parser("monitor")
    sub.add_parser("info")
    p = sub.add_parser("cmd")
    p.add_argument("--id", required=True)
    p.add_argument("--action", required=True)
    p.add_argument("--value")
    p.add_argument("--hue", type=int)
    p.add_argument("--saturation", type=int, default=100)
    p = sub.add_parser("scene")
    p.add_argument("--id", default="all-off")
    p = sub.add_parser("screenshot")
    p.add_argument("out", nargs="?", default="screenshot.png")
    p = sub.add_parser("tap")
    p.add_argument("x", type=int)
    p.add_argument("y", type=int)
    p = sub.add_parser("swipe")
    for a in ("x1", "y1", "x2", "y2"):
        p.add_argument(a, type=int)
    p = sub.add_parser("raw")
    p.add_argument("json")
    args = ap.parse_args()

    dev = Device(args.port or find_port(), args.verbose)
    c = args.command
    if c == "setup":
        cmd_setup(dev, args)
    elif c == "wifi":
        cmd_wifi(dev, args)
    elif c == "add-device":
        cmd_add_device(dev, args)
    elif c == "set-key":
        cmd_set_key(dev, args)
    elif c == "remove":
        check(dev.request({"cmd": "device.remove", "id": args.id}))
        print("Removed.")
    elif c == "list":
        cmd_list(dev, args)
    elif c == "info":
        print(json.dumps(dev.request({"cmd": "hello"}), indent=2))
    elif c == "diag":
        print(json.dumps(dev.request({"cmd": "diag"}, quiet_logs=False), indent=2))
        for line in dev.lines(1.5):
            print(line)
    elif c == "discover":
        cmd_discover(dev, args)
    elif c == "monitor":
        cmd_monitor(dev, args)
    elif c == "cmd":
        cmd_cmd(dev, args)
    elif c == "scene":
        check(dev.request({"cmd": "scene.run", "id": args.id}))
        r = dev.wait_events(15, lambda m: m.get("event") == "scene")
        print(r["message"] if r else "Scene started.")
    elif c == "screenshot":
        cmd_screenshot(dev, args)
    elif c == "tap":
        check(dev.request({"cmd": "ui.tap", "x": args.x, "y": args.y}))
    elif c == "swipe":
        check(dev.request({"cmd": "ui.swipe", "x1": args.x1, "y1": args.y1, "x2": args.x2, "y2": args.y2}))
    elif c == "raw":
        print(json.dumps(dev.request(json.loads(args.json)), indent=2))


if __name__ == "__main__":
    main()
