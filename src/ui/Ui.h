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
void injectSwipe(int x1, int y1, int x2, int y2, uint32_t durationMs = 300);
void dumpScreen();

#if HD_VOICE
// Voice build: opens the Listen screen (no-op when it is already showing).
void showVoiceListen();
#endif

}  // namespace ui
}  // namespace hd
