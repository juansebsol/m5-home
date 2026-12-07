// Home Deck Voice — screens, navigation and the LVGL port (UI task only).
//
// Same look as Home Deck (ui/Theme), its multi-tap keypad for names, and the
// same chrome: status bar on top, three tabs at the bottom over the Core2's
// touch buttons: [A] Listen, [B] Teach, [C] Words.
#pragma once

#include <lvgl.h>

#include <cstddef>
#include <cstdint>

#include "ui/Theme.h"
#include "voice/VoiceApp.h"

namespace hd {
namespace voice {
namespace vui {

enum class PageId : uint8_t { Listen, Teach, Words, Word, Rename };

class Page {
public:
    virtual ~Page() = default;
    virtual void build(lv_obj_t* root) = 0;
    virtual void onState(int deviceIndex) { (void)deviceIndex; }
    virtual void onVoice(const VoiceEvent& e) { (void)e; }
    virtual void onListenChanged() {}
    virtual void tick(uint32_t nowMs) { (void)nowMs; }  // every 40 ms
    virtual bool isRoot() const { return true; }        // shows the tab bar
    virtual int navIndex() const { return -1; }
    // Core2 touch buttons (0 = A, 1 = B, 2 = C). Return true when handled.
    virtual bool onButton(int b) { (void)b; return false; }
};

void begin();
void loop(uint32_t nowMs);
void onEvent(const AppEvent& e);
void onVoice(const VoiceEvent& e);
void onListenChanged();

void navigate(PageId id, int arg = -1);
void replace(PageId id, int arg = -1);
void back();
void goTab(int i);
PageId current();
void toast(const char* text, bool ok);
void haptic();

// Development aids over USB serial: synthetic tap / button, and LCD readback
// (same "@HDIMG" format as Home Deck's screenshot dump).
void injectTap(int x, int y, uint32_t holdMs = 90);
void pressButton(int b);
void dumpScreen();

Page* createPage(PageId id, int arg);

// Shared building blocks.
lv_obj_t* header(lv_obj_t* root, const char* title, lv_event_cb_t onBack = nullptr, void* ctx = nullptr);
lv_obj_t* column(lv_obj_t* root, int y);
uint32_t accentFor(DeviceType t);
const char* glyphFor(DeviceType t);
// One line about a device's connection/power, and its colour.
void deviceStatus(int index, char* out, size_t n, uint32_t& color);

}  // namespace vui
}  // namespace voice
}  // namespace hd
