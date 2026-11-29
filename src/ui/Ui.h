// Home Deck — touchscreen UI entry points (UI task only).
#pragma once

#include <cstdint>

#include "app/AppMessages.h"

namespace hd {
namespace ui {

void begin();
void loop(uint32_t nowMs);
void onEvent(const AppEvent& e);
void onConfigChanged();
void toast(const char* text, bool ok);
// Development aids (USB provisioning): synthetic tap and LCD readback.
void injectTap(int x, int y, uint32_t holdMs = 90);
void dumpScreen();

}  // namespace ui
}  // namespace hd
