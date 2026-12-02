// Home Deck — visual design system for the 320x240 Core2 display.
//
// Tokens follow docs/ui-design.md: dark surfaces, warm amber for lighting,
// cool blue for air, a 4 px spacing grid, 10-14 px radii, Montserrat type
// and Lucide outline icons. Every screen builds from these helpers so the
// interface stays consistent.
#pragma once

#include <lvgl.h>

#include "ui/fonts/hd_icons.h"

namespace hd {
namespace ui {
namespace theme {

// Colour tokens
constexpr uint32_t kBg = 0x101114;
constexpr uint32_t kSurface = 0x1B1E24;
constexpr uint32_t kSurfacePressed = 0x22262E;
constexpr uint32_t kRaised = 0x252932;
constexpr uint32_t kBorder = 0x303640;
constexpr uint32_t kText = 0xF5F7FA;
constexpr uint32_t kText2 = 0xA0A8B5;
constexpr uint32_t kMuted = 0x68717F;
constexpr uint32_t kLight = 0xEAC98D;
constexpr uint32_t kLightTint = 0x2A261E;  // surface washed with amber
constexpr uint32_t kFan = 0x80CEE8;
constexpr uint32_t kFanTint = 0x1A2930;    // surface washed with blue
constexpr uint32_t kRemote = 0xB9A7F2;     // infrared remotes: soft violet
constexpr uint32_t kRemoteTint = 0x231F30;
constexpr uint32_t kSuccess = 0x62C99A;
constexpr uint32_t kWarning = 0xE6B56B;
constexpr uint32_t kError = 0xE47777;

// Layout tokens
constexpr int kScreenW = 320;
constexpr int kScreenH = 240;
constexpr int kStatusH = 20;
constexpr int kNavH = 40;
constexpr int kPad = 12;
constexpr int kGap = 6;
constexpr int kRadius = 12;

inline lv_color_t c(uint32_t hex) { return lv_color_hex(hex); }

// Type scale
inline const lv_font_t* fCaption() { return &lv_font_montserrat_12; }
inline const lv_font_t* fBody() { return &lv_font_montserrat_14; }
inline const lv_font_t* fTitle() { return &lv_font_montserrat_16; }
inline const lv_font_t* fHeading() { return &lv_font_montserrat_20; }
inline const lv_font_t* fDisplay() { return &lv_font_montserrat_28; }
inline const lv_font_t* fHero() { return &lv_font_montserrat_40; }

void init(lv_display_t* disp);

// Primitive builders
lv_obj_t* box(lv_obj_t* parent);  // transparent, no padding, not scrollable
lv_obj_t* label(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color);
lv_obj_t* icon(lv_obj_t* parent, const char* glyph, const lv_font_t* font, uint32_t color);
lv_obj_t* surface(lv_obj_t* parent, int w, int h, int radius = kRadius);  // card background
lv_obj_t* iconCircle(lv_obj_t* parent, int size, const char* glyph, const lv_font_t* font);
lv_obj_t* pill(lv_obj_t* parent, const char* glyph, const char* text, int w, int h);
lv_obj_t* backButton(lv_obj_t* parent);

void styleSlider(lv_obj_t* slider, uint32_t accent);
void styleSwitch(lv_obj_t* sw, uint32_t accent);
void setGradientTrack(lv_obj_t* slider, const uint32_t* colors, int count);
void makeScrollable(lv_obj_t* obj);
// Single-line label that ends in "..." when it does not fit `width`.
void oneLine(lv_obj_t* label, int width);

}  // namespace theme
}  // namespace ui
}  // namespace hd
