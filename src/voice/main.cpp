// Home Deck Voice — a separate, simplified firmware for the Home Deck Core2:
// tap Listen, say a word you taught, and the device tied to that word switches.
// Built with `pio run -e voice`; see docs/voice.md.
#include <Arduino.h>

#include "voice/VoiceApp.h"

// LVGL rendering and serial commands run on the Arduino loop task.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void setup() { hd::voice::app().begin(); }

void loop() { hd::voice::app().loopUi(); }
