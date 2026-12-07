# Home Deck Voice

Home Deck with voice control: everything Home Deck does (Wi-Fi setup, Smart Life import, Shelly, IR remotes, scenes), plus a microphone button on the Home screen. Tap it, say a word you taught, and the device you tied to that word switches. It is the first real use of the tiny-voice engine (the repo next to this one): a 73 KB int8 model that learns any word from 8 recordings and recognises it on the Core2, with no cloud and no retraining.

It is the same code as Home Deck, built with `HD_VOICE=1` (`env:voice`). `env:home_deck` builds Home Deck without voice, exactly as before. The voice code is in `src/voice/`; Home Deck's own files only gain small `#if HD_VOICE` hooks.

## What it does

| Where | What you do |
|---|---|
| **Home → mic button** (next to *All off*) | Opens **Listen** and starts listening: say a word within 1.5 s. The card shows what it heard and did, e.g. *Desk lamp › off · Heard "Lamp off" 0.91 · done in 180 ms*, or *Not sure* with the closest word and its score. Tap the mic (or press **B**) to listen again. |
| **Settings → Voice** | Listen, every taught word and what it does, and **Teach a word**. Open a word to **Rename** it, **Teach again** (8 new takes, same word) or **Delete** it (tap the bin twice). |
| **Teach a word** | 1. Type a name on the keypad. 2. Pick a Shelly or Tuya/Smart Life device. 3. Pick **Toggle**, **Turn on** or **Turn off**. 4. Say the word 8 times: tap the mic (or press **B**) for each take. |

One word does one thing: "Lamp off" turns the desk lamp off. Two-step commands ("Fan" → "off") are not built yet.

Teaching uses tiny-voice's checks:

- **Too quiet:** a take whose loudest sample is under 1% of full scale isn't counted; say it again.
- **Odd take out:** after 8 takes, each take is compared with the average of the other 7. If the worst one scores under 0.55 (a cough, a different word, starting late), it is recorded again.
- **Sounds like another word:** if the new word's fingerprint is 0.85 or more similar to an existing word, the Core2 warns you before saving, because Listen would often answer "Not sure" between them.

## Hands-free (wake word)

Off by default. **Settings → Voice → Hands-free** turns it on; the first time, it asks you to teach a wake word (the name starts as "Hey Deck", then 8 takes, the same checks as a command). Then say the wake word, wait for the buzz, and say a command: the Core2 opens Listen as if you had tapped the mic. A mic icon in the status bar shows it is listening for the wake word.

- **What runs all the time:** the microphone streams into a 3 s ring in PSRAM (overwritten as it goes, never saved), and a loudness check looks at every 20 ms. Only a burst of speech 0.24–1.2 s long, followed by 0.3 s of quiet, goes to the model; clicks and long talk (TV, conversation) never do. The quiet level follows the room, so a running fan doesn't block it.
- **When it wakes:** the burst must score at least the **strictness** (Settings → Voice → Wake word, 0.80–0.95, default 0.85) against the wake word, *and* sound more like the wake word than any command by tiny-voice's margin (0.06). A command said on its own never wakes it.
- **On a wake:** a strong buzz (if haptics are on), the LED bar glows amber until the command is handled (even with *LED feedback* off), and Listen opens with its mic and progress ring, already listening.
- **When it doesn't listen:** during a Listen, while teaching or renaming (the stream pauses), and while Hands-free is off.
- **Storage:** the wake word in `/voice_wake.bin`, the switch and strictness in `/voice_settings.json`. Builds without Hands-free never read them.
- **Serial:** each check prints a `[WAKE]` line (score, strictness, closest command, decision, burst length, model time, running totals); `wake` prints the totals.

## Build and flash

The build needs the tiny-voice repo checked out next to this one (`../../61_tiny-voice/tiny-voice`). Its engine is used as a library from there, never copied; `lib_extra_dirs` in `platformio.ini` points at it.

```bash
pio run -e voice                 # build
pio run -e voice -t upload       # flash
pio device monitor -b 115200     # serial log, one [LISTEN] line per Listen
```

Back to Home Deck without voice: `pio run -e home_deck -t upload`.

**Your devices, keys and Wi-Fi stay.** Both builds use the same partition table (`default_16MB.csv`) and flashing writes only the firmware, so devices (`config.json`), local keys and Wi-Fi (NVS) carry over. Taught words go to their own file (`/voice_words.bin`) next to `config.json`, so switching builds keeps them. Restoring a full backup (`tools/backup/stack.py restore` or `restore-data`) puts back the flash as it was when the backup was taken, which removes words taught since.

## How it works

```
 Listen ─► voice task: M5.Mic records 1.5 s at 16 kHz (PSRAM, overwritten next time)
           ─► loudest 1 s ─► log-Mel features ─► int8 encoder ─► 64-number fingerprint
       ─► UI task: cosine similarity to every taught word
           accept the best only if score ≥ 0.787 AND it beats the runner-up by ≥ 0.06
       ─► Application::sendCommand(SetPower / TogglePower) ─► network task ─► DeviceManager
       ─► the device confirms ─► the card and the serial line show the round trip
```

- **A third task.** Home Deck's two tasks are unchanged (UI on core 1, network on core 0, priority 5). The voice task (core 0, priority 2) owns the microphone and the encoder, so recording and encoding never block the screen, and the network task and Wi-Fi stack outrank it. It talks to the UI task through two FreeRTOS queues; screens hear about changes through an `EventKind::Voice` app event.
- **The engine** is tiny-voice's C++ as is: `tv::loudestWindowStart`, `tv::logMelU8`, `tv::embed`, `tv::decide`, `tv::takeConsistency`, `tv::buildPrototype`. A word's fingerprint is the normalised mean of its 8 takes. The build uses `-O2 -ffp-contract=off` like tiny-voice, so the encoder stays bit-exact with its reference.
- **Memory.** Internal RAM is the tight resource (see [Measured](#measured)):
  - The encoder's 64,000-byte scratch lives in PSRAM. In internal RAM it is faster, but it left Wi-Fi unable to start.
  - The recording, features and event buffers are in PSRAM too.
  - The voice task stack is 4.5 KB; its measured peak is 2.5 KB.
  - The voice build uses 2 × 20-line display draw buffers instead of Home Deck's 2 × 40 (`HD_DRAW_LINES=20`). That gives back 25,600 B, enough for the voice task, the microphone and tiny-voice's own 13.3 KB of buffers.
- **Microphone:** the Core2's PDM mic shares I2S with the speaker. Home Deck never starts the speaker; the voice build only adds the mic (`board().begin(true)`). M5Unified 0.3.0 processes mic samples the same way as 0.2.29, the version tiny-voice was measured with (same gain, DC filter and decimation).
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

Home Deck's USB protocol (JSON, see the README) works as before. The voice build adds plain-text commands:

| Command | What it does |
|---|---|
| `listen` | Opens Listen and listens, same as the mic button |
| `words` | Taught words, what they do, and the decision rule |
| `mem` | Internal data RAM free (lowest ever, largest block), all internal RAM, PSRAM, where the encoder scratch is, the voice task's unused stack |
| `bench` | Time per word on tiny-voice's synthetic 1 s clip, 10 runs, with Wi-Fi, the screen and devices running |

The log also prints a `[MEMORY]` line once Wi-Fi has been up for 15 s with the screen and every device session running.

## Measured

On the Core2 (240 MHz), with Home Deck's 5 saved devices (2 Tuya lamps, a Tuya fan, a Shelly plug, an IR remote).

| What | Result |
|---|---|
| Firmware size (`pio run -e voice`) | 2,509,267 bytes of flash (38.3% of the 6.25 MB app partition); 106,248 bytes of static RAM. Home Deck without voice: 2,039,991 and 91,912 |
| Host tests (`pio test -e native`) | 58 of 58 pass, 7 of them for the words file (round trip bit for bit, corruption, another model's file, IDs never reused, the 64-word limit, names ignoring case) |
| Home Deck's setup after flashing | Kept: devices, keys and Wi-Fi loaded from flash; the 4 Shelly/Tuya devices are offered for words (the IR remote is not) |
| Encoder scratch in internal RAM | Doesn't fit with Wi-Fi (first, voice-only build): `wifi:create wifi task: failed to create task` |
| First full build (2 × 40-line draw buffers, 8 KB voice stack, my buffers in internal RAM) | Internal data RAM free **928 B** (lowest ever 44 B) with Wi-Fi up; mDNS failed with `Cannot allocate memory` |
| This build (2 × 20-line draw buffers, 4.5 KB voice stack, buffers in PSRAM), Wi-Fi, screen and devices running | Internal data RAM free **34,412 B** (lowest ever 26,048 B, largest block 30,708 B); all internal incl. IRAM 63,860 B; PSRAM free 3,727,116 B |
| Voice task stack | Peak 2,476 B of 4,608 B, after `bench` (encoder + `printf`) |
| Time per word (`bench`: 10 runs of tiny-voice's synthetic 1 s clip, Wi-Fi connected, scratch in PSRAM) | **295.5 ms**: front end 50.2 ms + encoder 245.3 ms (fastest 283.0, slowest 313.0). tiny-voice measured 227 ms with the scratch in internal RAM and no Wi-Fi |
| Wi-Fi | No drop in 30 minutes of normal running (screen, 5 devices, voice task idle). The USB screen dump (`{"cmd":"ui.screenshot"}`, about 27 s of serial output) dropped Wi-Fi each time it ran, for 25-50 s (reason 200, missed beacons). Not yet checked whether Home Deck without voice does the same |

### First voice test (one speaker, 4 words, 2026-12-06)

Four words taught, 8 takes each, no take had to be redone and no word was flagged as sounding like another:

| Word | Device | Take consistency |
|---|---|---|
| Right Light | Room Right Lamp (Tuya) | 0.73–0.86 |
| Left Light | Room Left Lamp (Tuya) | 0.78–0.94 |
| Fan | Fan (Tuya) | 0.76–0.94 |
| Scent | Diffuser (Shelly plug) | 0.86–0.96 |

Then 18 Listens over about 7 minutes, from the serial log:

| What | Result |
|---|---|
| Outcome | **12 recognised, and each device confirmed the command**: Right Light ×4, Left Light ×4, Scent ×2, Fan ×2. 6 answered "Not sure" and sent nothing: Right Light at 0.660, 0.636 and 0.717; Fan at 0.766 with a 0.725 lead (just under 0.787); one at 0.491 whose intended word wasn't recorded; one with almost no sound (peak 0.029, score 0.128). No Listen switched a different device than the word it picked |
| Scores when recognised | 0.823–0.939; leads over the runner-up 0.280–0.921 |
| Round trip, command sent → device confirmed | Tuya lamps 26–100 ms, Tuya fan 135–248 ms, Shelly plug 316–373 ms |
| Time per word on real speech | Front end 49.9–65.1 ms, encoder 245.1–290.5 ms, matching 0.09–0.13 ms; recording 1,443–1,465 ms. Teaching: encoder 243.1–275.7 ms over 32 takes |
| UI during recording + encoding (`ui_gap_ms`) | Longest UI loop pause 23–54 ms: the screen kept drawing |
| Wi-Fi | Up for every Listen; no disconnect and no crash in the whole session |

One speaker and 18 tries is a first check, not an accuracy figure. "Right Light" was the weak word: recognised 4 times, and the closest word in 3 of the "Not sure" answers. Its takes were the least consistent (0.73–0.86); teaching it again would likely help.

**Not tried yet with voice running:** a Smart Life import (its TLS buffers are in PSRAM, but it hasn't been run in this build), and words said by a second person.

### First hands-free test (one speaker, 2026-12-06)

| What | Result |
|---|---|
| Teaching "Hey Deck" | 8 takes, consistency 0.58–0.88 (quieter and less steady than the commands: peaks 0.069–0.119) |
| 1 min 45 s with Hands-free on | 17 checks, **0 wakes, 0 accidental wakes** |
| Scores of the tries that were probably "Hey Deck" (unlike any command) | 0.542–0.844 against 0.85 needed; at normal volume 0.837 and 0.844, a very loud try 0.642. Their closest command scored 0.06–0.41 |
| Other bursts | "Fan" said alone matched Fan at 0.912 and the wake word at 0.171: no wake. Everything else scored −0.22–0.48 against the wake word |
| Model cost | Front end 50.4–66.4 ms + encoder 233.5–278.0 ms per check; **4.9% of one core** over the run |
| Wi-Fi and memory during the run | No disconnect, no allocation error, no crash |

The wake word needs teaching again at a normal speaking volume and the same way each time; the slider's lowest setting (0.80) would still have missed most of these tries. Not measured yet: a full minute-by-minute false-wake rate with TV or conversation in the room.

## Limits

- **Misheard words switch things.** tiny-voice's default rule was calibrated for about 5% false accepts on same-speaker test data (4.6% measured there, not yet on this microphone). Don't tie words to plugs powering things that must stay on.
- **Toggle needs the device's state.** If Home Deck hasn't heard from the device yet, Toggle turns it on.
- **Push to talk only,** no wake word. One word, one action.
- **Shelly and Tuya only.** IR remotes aren't offered yet.
- **Similar words get confused** more as the list grows. tiny-voice measured closed-set accuracy of 93% at 10 words and 88% at 20 on its test data.
- **Internal RAM is tight.** About 34 KB stays free with everything running. Adding more always-on features to the voice build needs measuring first.
- **Short internal RAM dips.** With Hands-free off, internal data RAM briefly dropped to 76 B and mDNS failed to allocate three times in 15 minutes, probably bursts of Wi-Fi traffic (this Arduino core keeps Wi-Fi receive buffers in internal RAM). Not yet compared with Home Deck without voice.
