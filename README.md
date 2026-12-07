# Home Deck

A standalone touchscreen smart home controller for the **M5Stack Core2**. It controls Tuya / Smart Life lights, fans and plugs, Shelly plugs, and anything with an IR remote, directly over your Wi-Fi: no hub, no cloud, no Home Assistant, no computer left running.

![Home dashboard on the Core2: two lamps on, two fans off](docs/images/home.png)

- Local control over the Tuya LAN protocol (3.1, 3.3, 3.4) and the Shelly HTTP API. Tuya commands confirm in ~30–70 ms; everything keeps working with the internet down.
- Setup happens on the device: join Wi-Fi on the screen, import Tuya devices from the Smart Life app with a QR code, and pick Shelly devices from a list of what's on your network.
- Live state: changes made in Smart Life or at the device show up on the screen.
- Light controls (power, brightness, white temperature, colour), fan controls (power, speed, oscillation, mode), plug controls with live watts, scenes ("All off" for lights and fans, "Lights on").
- IR remotes: learn buttons from your TV's remote on the screen and send them from the Core2 (needs the M5Stack IR Unit).
- Device IP addresses are picked up from the devices' own broadcasts, so DHCP changes don't break anything.

## Hardware

| | |
|---|---|
| Board | M5Stack Core2 or Core2 for AWS (ESP32-D0WDQ6-V3, 16 MB flash, 8 MB PSRAM) |
| Wi-Fi | A 2.4 GHz network. Internet is only needed while importing devices |
| Devices | Tuya-based Wi-Fi devices (anything that works with Smart Life) and Shelly Gen2+ plugs. See [Supported devices](#supported-devices) |
| IR (optional) | M5Stack IR Unit on any Grove port, for TVs and other IR devices |

## Flash a new Core2

**1. Install PlatformIO.**

```bash
brew install platformio        # or: pipx install platformio
```

The Core2 uses a CP2104 or CH9102 USB serial chip. macOS 11+ and Linux already have drivers for both. On Windows, install the vendor driver.

**2. Clone and flash.** Plug the Core2 in with USB-C, then:

```bash
git clone https://github.com/juansebsol/m5-home.git
cd m5-home
pio run -t upload
```

The first build downloads the ESP32 toolchain and libraries (a few minutes). PlatformIO finds the port on its own. If more than one serial device is connected, add `--upload-port /dev/cu.usbserial-XXXX`. The upload runs at 460800 baud. If it fails with `Invalid head of packet`, set `upload_speed = 230400` in `platformio.ini`.

To keep the factory firmware, back it up before the first flash (about 13 minutes):

```bash
~/.platformio/packages/tool-esptool/esptool --baud 230400 read-flash 0 0x1000000 factory-backup.bin
```

**3. Set it up on the screen.**

1. **Set up Wi-Fi:** pick your network and type the password on the keypad. Nothing is saved until the connection works.
2. **Settings → Devices → Add device → Import from Smart Life.**
3. In Smart Life, open **Me → Settings → Account and Security → User Code**. Type that code on the Core2.
4. Scan the QR code from Smart Life (**+ → Scan**) and confirm.
5. Tick your devices and tap **Add**. They appear on the dashboard.

The import copies each device's name and local key once, then ends the Tuya session. It doesn't need a Tuya developer account. Day-to-day control never touches the cloud.

**Shelly:** **Settings → Devices → Add device → Shelly devices.** Home Deck lists every Shelly on the network with its name and live state. Tap one to switch it on and off and see which plug it is, then name it and tap **Add**. No account or key needed; the plug must already be on your Wi-Fi (set it up once in the Shelly app).

**IR remotes:** plug the IR Unit into any Grove port, then **Settings → Devices → Add device → IR remote** and name it. Tap **Learn Power**, press Power on your real remote close to the unit, tap **Test** while aiming at the TV, then **Save**. Add more buttons with **+ Learn**; hold a button to re-learn or delete it. The port is detected on the first capture. Buttons are stored in `/ir.json` on the device, so no reflashing.

> The QR sign-in uses the client ID Tuya issued to Home Assistant (it's the only public one for this flow), so Smart Life labels the request "Home Assistant". If Tuya ever blocks it, already-added devices keep working, and new ones can be added by hand (below).

## Back up and restore

Before you flash something else onto the Core2, save it with everything you set up: firmware, devices, keys, Wi-Fi and IR buttons. The backup takes about 12 minutes:

```bash
python3 tools/backup/stack.py backup
```

The backup goes to `private/backups/home-deck-<date>.bin`. It is checked against the board after reading. To put the Core2 back exactly as it was:

```bash
python3 tools/backup/stack.py restore private/backups/home-deck-<date>.bin
```

To keep a newer Home Deck build and restore only the settings, run `restore-data` with the same file. `list` shows your saved backups.

Backups hold device keys and your Wi-Fi password unencrypted. `private/` is git-ignored, so keep them there and don't share them. For a clean setup, flash normally (`pio run -t upload`) then tap **Settings → About & diagnostics → Reset configuration**.

## Adding devices by hand

Home Deck lists every Tuya device it hears on the network. **Add device** lets you pick one, choose its type, name it and type its 16-character local key. To find a local key, use the [Tuya IoT platform](https://iot.tuya.com) (Cloud project → Link App Account → API Explorer → Query Device Details → `local_key`).

Over USB instead:

```bash
python3 -m venv tools/provisioning/.venv && tools/provisioning/.venv/bin/pip install pyserial
tools/provisioning/.venv/bin/python tools/provisioning/homedeck.py add-device \
  --id <device-id> --name "Desk Lamp" --type light --profile feit-rgbw-v1
```

The key is read from a hidden prompt and never printed.

## Supported devices

| Profile | Devices | Controls | Verified |
|---|---|---|---|
| `feit-rgbw-v1` | Feit Electric BPA800/RGBW/AG/2 and other Tuya bulbs using DPS 1–5 | Power, brightness, temperature, colour | Power on hardware; brightness/colour ranges still to confirm |
| `tuya-fan-generic` | OmniBreeze tower fan (preset for product key `c85duuajuaqjvjaj`) | Power, speed 1–4, oscillation, mode (Normal/Natural/Sleep/Auto) | Yes |
| `tuya-switch-generic` | Plugs and switches with power on DP 1 | Power | Not yet |
| `shelly-switch` | Shelly Gen2+ plugs and relays, channel 0 (tested: Plus Plug US, firmware 1.1.0) | Power, watts, volts, amps, energy | Discovery and switching from the add screen. Gen1 follows the API docs, untested |

| `ir-remote` | Any IR remote. NEC, Samsung and Sony are decoded and re-sent cleanly; anything else is replayed as captured | Learned buttons, Power from the Home card | Samsung TV power, M5Stack IR Unit on port C |

Shelly state is polled every 2 s. Devices with a Shelly password aren't supported yet. Turning off a plug that's drawing more than 5 W asks for confirmation, and the Home card won't turn it off with one tap.

Not supported yet: protocol 3.5, newer bulbs that use DPS 20–24, and Zigbee/Bluetooth devices behind a Tuya hub. The OmniBreeze timer and display light are reported but not mapped.

To map a new device, watch its datapoints while you change it in Smart Life (`homedeck.py monitor`), then add a preset in `src/profiles/Profiles.cpp` (`productPreset`). Only map datapoints you've seen change.

## Home Deck Voice

Home Deck with voice control: tap the mic on Home, say a word you taught, and the device tied to that word switches (Settings → Voice to teach words). Recognition runs on the Core2 with the tiny-voice engine (its own repo, checked out next to this one); no cloud. Same app, built with `HD_VOICE=1`. Details, serial output and measurements: [docs/voice.md](docs/voice.md).

```bash
pio run -e voice -t upload       # Home Deck with voice
pio run -e home_deck -t upload   # Home Deck without voice (devices, Wi-Fi and taught words are kept)
```

## Development

### Layout

```text
src/
  app/            task model: UI task (LVGL) ↔ network task, via two FreeRTOS queues
  devices/        normalised device model, DeviceManager (optimistic state, scenes)
  drivers/tuya/   Tuya LAN protocol: framing, crypto, 3.4 key exchange, sessions, discovery
  drivers/shelly/ Shelly HTTP API (Gen1 + Gen2 RPC), polling session; found via mDNS
  drivers/ir/     IR codec (NEC/Samsung/Sony/raw), Grove port auto-detect, RMT transmit
  profiles/       DPS ↔ state/command mapping per device family, product presets
  network/        non-blocking sockets, Wi-Fi (try-before-save credentials)
  cloud/          one-time Smart Life QR import
  storage/        versioned JSON config (LittleFS), keys + Wi-Fi in NVS
  provisioning/   USB serial JSON protocol
  hardware/       M5Unified: display, power, haptics, LED bar, RTC
  ui/             LVGL 9 screens, theme, multi-tap keypad, Lucide icon fonts
  voice/          voice control (env:voice, HD_VOICE=1): microphone, tiny-voice engine, taught words, voice screens
test/native/      host unit tests
tools/            discovery listener, test-vector generator, USB tool, font builder, backup/restore
```

Pinned dependencies: espressif32 8.0.0 (Arduino core 3.3.12), M5Unified/M5GFX 0.3.0, LVGL 9.5.0, ArduinoJson 7.4.3.

### Tests

The protocol, profile and config code is plain C++ and runs on your computer. Frames are checked byte-for-byte against output from [TuyAPI](https://github.com/codetheweb/tuyapi).

```bash
brew install mbedtls@3          # Debian/Ubuntu: apt install libmbedtls-dev (mbedTLS 4 won't work)
pio test -e native
```

If linking fails with `unknown architecture arm64e.x1` on macOS, your Command Line Tools SDK is newer than Xcode's linker. Prefix the command with `SDKROOT="$(xcode-select -p)/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk"`.

Regenerate the test vectors (needs a TuyAPI checkout, synthetic keys only):

```bash
node tools/device-validation/gen-vectors.js > test/native/test_tuya_protocol/vectors.h
```

### USB tool

`tools/provisioning/homedeck.py` talks to the firmware's line-based JSON protocol at 115200 baud (replies start with `@HD `). Opening the port resets the Core2.

| Command | What it does |
|---|---|
| `info`, `diag` | Firmware, Wi-Fi, heap, per-device status and latency |
| `list` | Configured devices and their live state |
| `discover` | Tuya devices the Core2 hears on the network |
| `monitor` | Logs and live device state changes |
| `cmd --id X --action power --value on` | Send a command (`power`, `brightness`, `colorTemp`, `color`, `speed`, …) |
| `wifi`, `add-device`, `set-key`, `remove` | Provisioning. Secrets come from hidden prompts |
| `screenshot out.png`, `tap X Y`, `swipe X1 Y1 X2 Y2` | Read the LCD back / inject touches, for UI work |

### Notes

- IR transmit range with the M5 IR Unit is short (a couple of metres, aimed). `homedeck.py raw '{"cmd":"ir.selftest"}'` checks the LED against the unit's own receiver.
- The bulbs accept one local connection at a time. After the Core2 reboots, they can take up to a minute to drop the old session and accept the new one.
- Keys are stored in NVS, which isn't encrypted unless you enable flash encryption. Treat the device like a house key.
- Rebuild the icon fonts after changing the icon list: `cd tools/fonts && npm ci && npm run build`.
