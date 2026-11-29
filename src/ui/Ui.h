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

}  // namespace ui
}  // namespace hd
