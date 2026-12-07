// Home Deck — shared declarations for UI screens.
#pragma once

#include <lvgl.h>

#include <cstddef>
#include <cstdint>

#include "app/AppMessages.h"
#include "app/Application.h"
#include "ui/Theme.h"

namespace hd {
namespace ui {

enum class PageId : uint8_t { Home, Scenes, Settings, Light, Fan, Devices, DeviceInfo, Display, About, Setup, AddDevice, Wifi, WifiSetup, SmartLifeImport, Plug, AddShelly, Remote, AddRemote,
                            VoiceListen, Voice, VoiceWord, VoiceTeach, VoiceRename, VoiceWake };  // Voice*: voice build only

class Page {
public:
    virtual ~Page() = default;
    virtual void build(lv_obj_t* root) = 0;
    virtual void onState(int deviceIndex) { (void)deviceIndex; }
    virtual void onEvent(const AppEvent& e) { (void)e; }
    virtual void tick(uint32_t nowMs) { (void)nowMs; }
    virtual bool isRoot() const { return true; }       // shows the navigation bar
    virtual bool showsStatusBar() const { return true; }
    virtual bool rebuildOnConfigChange() const { return true; }  // multi-step flows opt out
    virtual int navIndex() const { return -1; }       // highlighted tab
    // Core2 touch buttons (0 = A, 1 = B, 2 = C). Return true when the page handled it.
    virtual bool onButton(int b) { (void)b; return false; }
};

void navigate(PageId id, int arg = -1);
void replace(PageId id, int arg = -1);
void back();
Page* createPage(PageId id, int arg);

// Device helpers shared by screens.
UiModel& model();
uint32_t accentFor(DeviceType t);
uint32_t tintFor(DeviceType t);
const char* glyphFor(DeviceType t);
// Short status line for cards/lists, and its colour.
void statusLine(int index, char* out, size_t n, uint32_t& color);
const char* connectionLabel(const DeviceState& s);
// Plug power: one decimal below 10 W ("8.5 W"), whole watts above ("85 W").
void formatWatts(uint32_t deciWatts, char* out, size_t n);
uint32_t sendCommand(int index, CommandType t, int32_t value = 0, uint16_t hue = 0, uint8_t sat = 0);
void haptic();

}  // namespace ui
}  // namespace hd
