# Home Deck Voice

A separate, simplified firmware for the Home Deck Core2: tap **Listen**, say a word you taught it, and the device you tied to that word switches. It is the first real use of the tiny-voice engine (the repo next to this one): a 73 KB int8 model that learns any word from 8 recordings and recognises it on the Core2, with no cloud and no retraining.

Home Deck itself is unchanged. The voice build is its own PlatformIO environment (`env:voice`, code in `src/voice/`) and reuses Home Deck's Wi-Fi, storage, Shelly and Tuya drivers, `DeviceManager`, theme and multi-tap keypad.

## What it does

The three tabs sit over the Core2's touch buttons **[A] [B] [C]**.

| Screen | What you do |
|---|---|
| **[A] Listen** | Tap the microphone (or press A), then say a word within 1.5 s. The card shows what it heard and did, e.g. *Desk lamp › off · Heard "Lamp off" 0.91 · done in 180 ms*, or *Not sure* with the closest word and its score. |
| **[B] Teach** | 1. Type a name on the keypad. 2. Pick one of the devices Home Deck saved (Shelly or Tuya/Smart Life). 3. Pick **Toggle**, **Turn on** or **Turn off**. 4. Say the word 8 times (tap the microphone or press B for each take). |
| **[C] Words** | Every taught word and what it does. Open one to **Rename** it, **Teach again** (8 new takes, same word) or **Delete** it (tap the bin twice). |

One word does one thing: "Lamp off" turns the desk lamp off. Two-step commands ("Fan" → "off") are not built yet.

Teaching uses tiny-voice's checks:

- **Too quiet:** a take whose loudest sample is under 1% of full scale isn't counted; say it again.
- **Odd take out:** after 8 takes, each take is compared with the average of the other 7. If the worst one scores under 0.55 (a cough, a different word, starting late), it is recorded again.
- **Sounds like another word:** if the new word's fingerprint is 0.85 or more similar to an existing word, the Core2 warns you before saving, because Listen would often answer "Not sure" between them.

## Build and flash

The build needs the tiny-voice repo checked out next to this one (`../../61_tiny-voice/tiny-voice`). Its engine is used as a library from there, never copied; `lib_extra_dirs` in `platformio.ini` points at it.

```bash
pio run -e voice                 # build
pio run -e voice -t upload       # flash (replaces the firmware on the Core2)
pio device monitor -b 115200     # serial log, one [LISTEN] line per Listen
```

To go back to the full Home Deck:

```bash
pio run -e home_deck -t upload
```

**Your devices, keys and Wi-Fi stay.** Both builds use the same partition table (`default_16MB.csv`), and flashing writes only the firmware, so the voice build reads what Home Deck saved: `config.json` on LittleFS, local keys and Wi-Fi in NVS. Taught words go to their own file (`/voice_words.bin`) next to `config.json`, so switching between the two builds keeps both. Restoring a full backup (`tools/backup/stack.py restore` or `restore-data`) puts back the flash as it was when the backup was taken, which removes words taught since.

The voice build can't add devices or join Wi-Fi. Set those up in Home Deck first.

## How it works

```
 Listen tapped ─► voice task: M5.Mic records 1.5 s at 16 kHz (PSRAM, overwritten next time)
                  ─► loudest 1 s ─► log-Mel features ─► int8 encoder ─► 64-number fingerprint
                ─► UI task: cosine similarity to every taught word
                  accept the best only if score ≥ 0.787 AND it beats the runner-up by ≥ 0.06
                ─► network task: DeviceManager.execute(SetPower / TogglePower)
                ─► the device confirms ─► the card and the serial line show the round trip
```

- **Three tasks**, talking only through FreeRTOS queues, the same pattern as Home Deck's `Application`:
  - UI task (core 1): touch, LVGL, the word list, every decision.
  - Network task (core 0, priority 5): Wi-Fi, Tuya discovery, mDNS, device sessions.
  - Voice task (core 0, priority 2): microphone and encoder.

  Recording and encoding never block the screen, and the network task and Wi-Fi stack outrank the encoder.
- **The engine** is tiny-voice's C++ as is: `tv::loudestWindowStart`, `tv::logMelU8`, `tv::embed`, `tv::decide`, `tv::takeConsistency`, `tv::buildPrototype`. A word's fingerprint is the normalised mean of its 8 takes. The build uses `-O2 -ffp-contract=off` like tiny-voice, so the encoder stays bit-exact with its reference.
- **Memory:** the encoder's 64,000-byte scratch lives in PSRAM. In internal RAM it is faster, but on the Core2 it left Wi-Fi unable to start (see [Measured](#measured)). `-DHD_VOICE_SCRATCH_INTERNAL=1` puts it back in internal RAM, for a build without Wi-Fi.
- **Microphone:** the Core2's PDM mic shares I2S with the speaker. Home Deck never starts the speaker, and the voice build only adds the mic (`board().begin(true)`). M5Unified 0.3.0 processes the mic samples the same way as 0.2.29, the version tiny-voice was measured with (same gain, DC filter and decimation).
- **Storage:** `/voice_words.bin` holds each word's ID (`word_001`…, never reused), name, device ID, action, takes and fingerprint (64 float32). It is versioned and checksummed, and records which voice model made the fingerprints. A damaged file, or one from another model, is set aside as `/voice_words.bad` rather than half-loaded. Up to 64 words. **No audio is ever stored or sent.**

## Serial

Every Listen prints one line once its outcome is final:

```
[LISTEN] best="Lamp off" score=0.912 margin=0.214 decision=recognized command="Desk lamp off" result=confirmed rtt_ms=183 | peak=0.214 record_ms=1520 frontend_ms=40.3 encoder_ms=190.1 match_ms=0.02 ui_gap_ms=21 wifi=up words=3
```

(The values above only show the format; real ones are in [Measured](#measured).)

| Field | Meaning |
|---|---|
| `best`, `score`, `margin` | Closest word, its cosine similarity, and its lead over the runner-up (`n/a` with one word) |
| `decision` | `recognized`, `not-sure(low-similarity)`, `not-sure(ambiguous)`, `not-heard` (peak under 1%) or `mic-failed` |
| `command`, `result`, `rtt_ms` | What was sent, and `confirmed` / `failed` / `no-answer` (nothing in 10 s) / `not-sent`, with the time from sending the command to the device confirming it, measured on the Core2 |
| `record_ms`, `frontend_ms`, `encoder_ms`, `match_ms` | Time for each step of this word |
| `ui_gap_ms` | Longest pause of the UI loop while recording and encoding (shows whether the screen froze) |
| `wifi` | Whether Wi-Fi was up when the outcome was printed |

Commands (115200 baud, one per line):

| Command | What it does |
|---|---|
| `listen` | Same as tapping Listen |
| `words` / `devices` | Taught words, and Home Deck's devices with their state |
| `mem` | Internal RAM free (and lowest ever, largest block), PSRAM free, where the encoder scratch is |
| `bench` | Time per word on tiny-voice's synthetic 1 s clip, 10 runs, with Wi-Fi and the screen running |
| `tap X Y`, `btn a\|b\|c`, `shot` | Touch and button injection and an `@HDIMG` screen dump, for UI work |

The log also prints a `[MEMORY]` line at startup and another once Wi-Fi has been up for 15 s with the screen and every device session running.

## Measured

| What | Result |
|---|---|
| Firmware size (`pio run -e voice`) | 2,074,159 bytes of flash (31.6% of the 6.25 MB app partition); 80,432 bytes of static RAM |
| Host tests (`pio test -e native`) | 58 of 58 pass, 7 of them for the words file (round trip bit for bit, corruption, another model's file, IDs never reused, the 64-word limit, names ignoring case) |
| Home Deck's setup after flashing | Kept: the voice build loaded Home Deck's 5 devices and its Wi-Fi from flash, and the 4 Shelly/Tuya ones came online (2 Tuya lamps, a Tuya fan, a Shelly plug; the IR remote is not offered) |
| Encoder scratch in internal RAM | Doesn't fit with Wi-Fi: allocated first at boot, it left Wi-Fi unable to start (`wifi:create wifi task: failed to create task`) |
| Memory with the scratch in PSRAM, Wi-Fi up, screen and 5 devices running | Internal data RAM free 30,028 B (lowest ever 20,204 B, largest block 26,612 B); all internal RAM including IRAM 60,592 B; PSRAM free 3,729,856 B |
| Time per word (`bench`: 10 runs of tiny-voice's synthetic 1 s clip, 240 MHz, Wi-Fi connected, scratch in PSRAM) | **292.7 ms**: front end 48.7 ms + encoder 244.0 ms (fastest 283.8, slowest 312.0). tiny-voice measured 227 ms with the scratch in internal RAM and no Wi-Fi |

**Not measured yet on the Core2:** a taught word switching a real device (with its score, margin and round trip), time per word on real speech through Listen, and `ui_gap_ms` during a Listen. None of these numbers should be assumed until a `[LISTEN]` line shows them.

## Limits

- **Misheard words switch things.** tiny-voice's default rule was calibrated for about 5% false accepts on same-speaker test data (4.6% measured there, not yet on this microphone). Don't tie words to plugs powering things that must stay on.
- **Toggle needs the device's state.** If Home Deck hasn't heard from the device yet, Toggle turns it on.
- **Push to talk only,** no wake word. One word, one action.
- **Shelly and Tuya only.** IR remotes aren't offered yet.
- **Similar words get confused** more as the list grows. tiny-voice measured closed-set accuracy of 93% at 10 words and 88% at 20 on its test data.
