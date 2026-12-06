#!/usr/bin/env python3
"""Back up and restore a Core2's whole flash: firmware, devices, keys, Wi-Fi, IR buttons.

    python3 tools/backup/stack.py backup                 # saves private/backups/home-deck-<date>.bin
    python3 tools/backup/stack.py list                   # shows saved backups
    python3 tools/backup/stack.py restore FILE           # puts the Core2 back exactly as it was
    python3 tools/backup/stack.py restore-data FILE      # keeps current firmware, restores only settings

`restore` brings back the firmware that was on the board too. `restore-data`
writes only the settings partitions (nvs + spiffs) onto whatever Home Deck
firmware is flashed now, so a newer build keeps your devices.

Backups contain device keys and the Wi-Fi password in plain form. They go to
private/backups/, which git ignores. Don't share them.
"""

import argparse
import datetime
import pathlib
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
BACKUPS = ROOT / "private" / "backups"
FLASH_SIZE = 16 * 1024 * 1024
TABLE_OFFSET = 0x8000
DATA_PARTITIONS = ("nvs", "spiffs")  # settings: keys + Wi-Fi (nvs), config.json + ir.json (spiffs)


def esptool_path():
    tool = pathlib.Path.home() / ".platformio/packages/tool-esptool/esptool"
    if tool.exists():
        return [str(tool)]
    return [sys.executable, "-m", "esptool"]


def find_port():
    ports = sorted(pathlib.Path("/dev").glob("cu.usbserial-*")) + sorted(pathlib.Path("/dev").glob("ttyUSB*"))
    if not ports:
        sys.exit("No Core2 found on USB. Plug it in, or pass --port.")
    return str(ports[0])


def esptool(args, port, baud):
    cmd = esptool_path() + ["--chip", "esp32", "--port", port, "--baud", str(baud)] + args
    if subprocess.run(cmd).returncode != 0:
        sys.exit("esptool failed (see above). Try again with --baud 115200.")


def partitions(image):
    """Parse the ESP32 partition table inside a flash image: {name: (offset, size)}."""
    out = {}
    for i in range(0, 0xC00, 32):
        entry = image[TABLE_OFFSET + i:TABLE_OFFSET + i + 32]
        if entry[:2] != b"\xaa\x50":
            break
        offset, size = struct.unpack_from("<II", entry, 4)
        name = entry[12:28].split(b"\0")[0].decode(errors="replace")
        out[name] = (offset, size)
    return out


def check_image(path):
    image = pathlib.Path(path).read_bytes()
    if len(image) != FLASH_SIZE:
        sys.exit(f"{path} is {len(image)} bytes, expected a full 16 MB backup.")
    parts = partitions(image)
    missing = [p for p in DATA_PARTITIONS if p not in parts]
    if missing:
        sys.exit(f"{path} has no partition table with {', '.join(missing)}: not a Core2 backup?")
    return image, parts


def describe(path):
    image, parts = check_image(path)
    for name in DATA_PARTITIONS:
        off, size = parts[name]
        used = image[off:off + size].strip(b"\xff") != b""
        state = "has data" if used else "empty"
        print(f"  {name:7} {size // 1024:5} KB  {state}")


def cmd_backup(a):
    BACKUPS.mkdir(parents=True, exist_ok=True)
    name = a.name or datetime.datetime.now().strftime("home-deck-%Y%m%d-%H%M")
    out = BACKUPS / f"{name}.bin"
    if out.exists():
        sys.exit(f"{out} already exists. Pick another --name.")
    print(f"Reading 16 MB from {a.port} (about 12 minutes)...")
    esptool(["read-flash", "0", str(FLASH_SIZE), str(out)], a.port, a.baud)
    print("Checking the copy against the board...")
    esptool(["verify-flash", "0", str(out)], a.port, a.baud)
    print(f"\nSaved and verified: {out}")
    describe(out)


def cmd_list(_):
    files = sorted(BACKUPS.glob("*.bin"))
    if not files:
        print(f"No backups in {BACKUPS}")
    for f in files:
        print(f"{f.name}  ({f.stat().st_size // (1024 * 1024)} MB)")
        try:
            describe(f)
        except SystemExit as e:
            print(f"  {e}")


def confirm(msg, yes):
    if yes:
        return
    if input(f"{msg} Type yes to continue: ").strip().lower() != "yes":
        sys.exit("Cancelled.")


def cmd_restore(a):
    check_image(a.file)
    confirm(f"This replaces everything on the Core2 with {a.file}.", a.yes)
    esptool(["write-flash", "0", a.file], a.port, a.baud)
    print("Restored. The Core2 restarts with the backed-up firmware and devices.")


def cmd_restore_data(a):
    image, parts = check_image(a.file)
    confirm("This replaces the Core2's devices, keys, Wi-Fi and IR buttons (firmware stays).", a.yes)
    with tempfile.TemporaryDirectory() as tmp:
        args = ["write-flash"]
        for name in DATA_PARTITIONS:
            off, size = parts[name]
            part = pathlib.Path(tmp) / f"{name}.bin"
            part.write_bytes(image[off:off + size])
            args += [hex(off), str(part)]
        esptool(args, a.port, a.baud)
    print("Settings restored. If the board runs a different partition layout, flash Home Deck first.")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", help="serial port (default: first USB serial device)")
    p.add_argument("--baud", type=int, default=230400)
    sub = p.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("backup", help="save the whole flash")
    b.add_argument("--name", help="file name without .bin (default: home-deck-<date>)")
    sub.add_parser("list", help="show saved backups")
    for name in ("restore", "restore-data"):
        r = sub.add_parser(name)
        r.add_argument("file")
        r.add_argument("--yes", action="store_true", help="skip the confirmation")
    a = p.parse_args()
    if a.cmd != "list" and not a.port:
        a.port = find_port()
    {"backup": cmd_backup, "list": cmd_list, "restore": cmd_restore, "restore-data": cmd_restore_data}[a.cmd](a)


if __name__ == "__main__":
    main()
