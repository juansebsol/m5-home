// Home Deck — standalone, local-first smart home controller for M5Stack Core2.
#include <Arduino.h>

#include "app/Application.h"

// LVGL rendering, JSON handling and provisioning run on the Arduino loop task.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void setup() { hd::app().begin(); }

void loop() { hd::app().loopUi(); }
