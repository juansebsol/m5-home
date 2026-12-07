// Scenes, Settings, Device management, Display, About/diagnostics, onboarding.
#include <Arduino.h>
#include <WiFi.h>

#include <cstdio>
#include <cstring>

#include "hardware/Board.h"
#include "storage/Storage.h"
#include "ui/Ui.h"
#include "ui/UiInternal.h"
#include "version.h"

#if HD_VOICE
#include "voice/WordStore.h"
#endif

namespace hd {
namespace ui {

using namespace theme;

Page* createHomePage();
Page* createLightPage(int index);
Page* createFanPage(int index);
Page* createWifiSetupPage();
Page* createAddDevicePage();
Page* createImportPage();
Page* createPlugPage(int index);
Page* createAddShellyPage();
Page* createRemotePage(int index);
Page* createAddRemotePage();
#if HD_VOICE
Page* createVoicePage(PageId id, int arg);  // voice/VoiceScreens.cpp
#endif

namespace {

lv_obj_t* pageTitle(lv_obj_t* root, const char* text) {
    lv_obj_t* t = label(root, text, fHeading(), kText);
    lv_obj_set_pos(t, kPad, 8);
    return t;
}

// Detail-page header with back button.
lv_obj_t* detailHeader(lv_obj_t* root, const char* text) {
    lv_obj_t* bar = box(root);
    lv_obj_set_size(bar, kScreenW, 44);
    lv_obj_t* b = backButton(bar);
    lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
    lv_obj_add_event_cb(
        b,
        [](lv_event_t*) {
            haptic();
            back();
        },
        LV_EVENT_CLICKED, nullptr);
    lv_obj_t* t = label(bar, text, fTitle(), kText);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 48, 0);
    return bar;
}

lv_obj_t* column(lv_obj_t* root, int y) {
    lv_obj_t* col = box(root);
    lv_obj_set_pos(col, 0, y);
    lv_obj_set_size(col, kScreenW, lv_obj_get_height(root) - y);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 6, 0);
    lv_obj_set_style_pad_bottom(col, 8, 0);
    makeScrollable(col);
    return col;
}

// List row: tinted icon tile, title, optional value, optional chevron.
lv_obj_t* listRow(lv_obj_t* parent, const char* glyph, uint32_t tint, const char* title, const char* value,
                  bool chevron, lv_obj_t** valueOut = nullptr) {
    lv_obj_t* row = surface(parent, 296, 42, 12);
    if (chevron) lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* tile = box(row);
    lv_obj_set_size(tile, 28, 28);
    lv_obj_align(tile, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_radius(tile, 8, 0);
    lv_obj_set_style_bg_color(tile, c(kRaised), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_t* i = icon(tile, glyph, &hd_icons_16, tint);
    lv_obj_center(i);
    lv_obj_t* t = label(row, title, fBody(), kText);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 46, 0);
    lv_obj_t* v = nullptr;
    if (value) {
        v = label(row, value, fCaption(), kText2);
        lv_obj_set_style_max_width(v, 140, 0);
        lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(v, LV_ALIGN_RIGHT_MID, chevron ? -30 : -12, 0);
    }
    if (chevron) {
        lv_obj_t* ch = icon(row, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
        lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -10, 0);
    }
    if (valueOut) *valueOut = v;
    return row;
}

lv_obj_t* switchRow(lv_obj_t* parent, const char* glyph, uint32_t tint, const char* title, bool on) {
    lv_obj_t* row = listRow(parent, glyph, tint, title, nullptr, false);
    lv_obj_t* sw = lv_switch_create(row);
    styleSwitch(sw, kSuccess);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_set_state(sw, LV_STATE_CHECKED, on);
    return sw;
}

void saveSettings(void (*fn)(Settings&, int), int value) {
    configService().mutate([&](AppConfig& c) {
        fn(c.settings, value);
        return true;
    });
    app().reloadConfig();
}

// ======================================================================== Scenes

class ScenesPage : public Page {
public:
    int navIndex() const override { return 1; }

    void build(lv_obj_t* root) override {
        pageTitle(root, "Scenes");
        lv_obj_t* grid = box(root);
        lv_obj_set_pos(grid, 0, 40);
        lv_obj_set_size(grid, kScreenW, lv_obj_get_height(root) - 40);
        lv_obj_set_style_pad_hor(grid, 10, 0);
        lv_obj_set_style_pad_row(grid, kGap, 0);
        lv_obj_set_style_pad_column(grid, kGap, 0);
        lv_obj_set_style_pad_bottom(grid, 6, 0);
        lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
        makeScrollable(grid);

        addTile(grid, "all-off", "All off", HD_ICON_POWER, kText2);
        addTile(grid, "all-lights-on", "Lights on", HD_ICON_SUN, kLight);
        const AppConfig& cfg = *model().config;
        for (uint8_t i = 0; i < cfg.sceneCount && count_ < kMaxTiles; ++i) {
            addTile(grid, cfg.scenes[i].id, cfg.scenes[i].name, glyphForScene(cfg.scenes[i].icon), kFan);
        }
        if (count_ <= 2) {
            lv_obj_t* hint = label(grid, "Add your own scenes (Bedtime, Reading...)\nwith config.import over USB.",
                                   fCaption(), kMuted);
            lv_obj_set_width(hint, 296);
            lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_margin_top(hint, 10, 0);
        }
    }

    void onEvent(const AppEvent& e) override {
        if (e.kind != EventKind::SceneResult) return;
        for (int i = 0; i < count_; ++i) {
            if (tiles_[i].spinner) {
                lv_obj_delete(tiles_[i].spinner);
                tiles_[i].spinner = nullptr;
            }
        }
    }

private:
    static constexpr int kMaxTiles = 10;
    struct Tile {
        char id[16];
        lv_obj_t* obj;
        lv_obj_t* spinner;
    };

    static const char* glyphForScene(const char* name) {
        if (!strcmp(name, "moon") || !strcmp(name, "bed")) return HD_ICON_MOON;
        if (!strcmp(name, "book") || !strcmp(name, "book-open")) return HD_ICON_BOOK_OPEN;
        if (!strcmp(name, "briefcase") || !strcmp(name, "work")) return HD_ICON_BRIEFCASE;
        if (!strcmp(name, "sun")) return HD_ICON_SUN;
        if (!strcmp(name, "sunrise")) return HD_ICON_SUNRISE;
        if (!strcmp(name, "sparkles")) return HD_ICON_SPARKLES;
        if (!strcmp(name, "fan")) return HD_ICON_FAN;
        if (!strcmp(name, "leaf")) return HD_ICON_LEAF;
        return HD_ICON_LAYERS;
    }

    void addTile(lv_obj_t* grid, const char* id, const char* name, const char* glyph, uint32_t tint) {
        Tile& t = tiles_[count_++];
        copyStr(t.id, id);
        t.spinner = nullptr;
        t.obj = surface(grid, 147, 62, 14);
        lv_obj_add_flag(t.obj, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t* circle = iconCircle(t.obj, 38, glyph, &hd_icons_20);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(tint), 0);
        lv_obj_align(circle, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_t* l = label(t.obj, name, fBody(), kText);
        oneLine(l, 84);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 56, 0);
        lv_obj_add_event_cb(t.obj, onTile, LV_EVENT_CLICKED, &t);
    }

    static void onTile(lv_event_t* e) {
        Tile* t = static_cast<Tile*>(lv_event_get_user_data(e));
        haptic();
        if (!t->spinner) {
            t->spinner = lv_spinner_create(t->obj);
            lv_spinner_set_anim_params(t->spinner, 900, 240);
            lv_obj_set_size(t->spinner, 44, 44);
            lv_obj_align(t->spinner, LV_ALIGN_LEFT_MID, 7, 0);
            lv_obj_remove_flag(t->spinner, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_arc_width(t->spinner, 2, LV_PART_MAIN);
            lv_obj_set_style_arc_opa(t->spinner, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_arc_width(t->spinner, 2, LV_PART_INDICATOR);
            lv_obj_set_style_arc_color(t->spinner, c(kText2), LV_PART_INDICATOR);
        }
        app().runScene(t->id);
    }

    Tile tiles_[kMaxTiles];
    int count_ = 0;
};

// ======================================================================== Settings

class SettingsPage : public Page {
public:
    int navIndex() const override { return 2; }

    void build(lv_obj_t* root) override {
        const UiModel& m = model();
        pageTitle(root, "Settings");
        lv_obj_t* col = column(root, 40);

        char buf[40];
        snprintf(buf, sizeof(buf), "%s", m.wifiConfigured ? m.ssid : "Not set up");
        lv_obj_t* wifi = listRow(col, m.wifiUp ? HD_ICON_WIFI : HD_ICON_WIFI_OFF, m.wifiUp ? kSuccess : kError,
                                 "Wi-Fi", buf, true);
        lv_obj_add_event_cb(wifi, [](lv_event_t*) { haptic(); navigate(PageId::Wifi); }, LV_EVENT_CLICKED, nullptr);

        snprintf(buf, sizeof(buf), "%u", m.config->deviceCount);
        lv_obj_t* devs = listRow(col, HD_ICON_HOUSE, kLight, "Devices", buf, true);
        lv_obj_add_event_cb(devs, [](lv_event_t*) { haptic(); navigate(PageId::Devices); }, LV_EVENT_CLICKED, nullptr);
#if HD_VOICE
        const int nWords = voice::words().count();
        snprintf(buf, sizeof(buf), "%d word%s", nWords, nWords == 1 ? "" : "s");
        lv_obj_t* voiceRow = listRow(col, HD_ICON_MIC, kLight, "Voice", buf, true);
        lv_obj_add_event_cb(voiceRow, [](lv_event_t*) { haptic(); navigate(PageId::Voice); }, LV_EVENT_CLICKED, nullptr);
#endif

        snprintf(buf, sizeof(buf), "%u%%", m.config->settings.displayBrightness);
        lv_obj_t* disp = listRow(col, HD_ICON_MONITOR, kFan, "Display", buf, true);
        lv_obj_add_event_cb(disp, [](lv_event_t*) { haptic(); navigate(PageId::Display); }, LV_EVENT_CLICKED, nullptr);

        lv_obj_t* hap = switchRow(col, HD_ICON_VIBRATE, kText2, "Haptics", m.config->settings.haptics);
        lv_obj_add_event_cb(
            hap,
            [](lv_event_t* e) {
                const bool on = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
                saveSettings([](Settings& s, int v) { s.haptics = v != 0; }, on);
                if (on) haptic();
            },
            LV_EVENT_VALUE_CHANGED, nullptr);

        lv_obj_t* led = switchRow(col, HD_ICON_SPARKLES, kText2, "LED feedback", m.config->settings.ledFeedback);
        lv_obj_add_event_cb(
            led,
            [](lv_event_t* e) {
                const bool on = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
                saveSettings([](Settings& s, int v) { s.ledFeedback = v != 0; }, on);
                if (on) board().led(LedSignal::Success);
            },
            LV_EVENT_VALUE_CHANGED, nullptr);

        lv_obj_t* about = listRow(col, HD_ICON_INFO, kText2, "About & diagnostics", HD_VERSION, true);
        lv_obj_add_event_cb(about, [](lv_event_t*) { haptic(); navigate(PageId::About); }, LV_EVENT_CLICKED, nullptr);
    }
};

// ======================================================================== Display

class DisplayPage : public Page {
public:
    bool isRoot() const override { return false; }
    void build(lv_obj_t* root) override {
        const Settings& s = model().config->settings;
        detailHeader(root, "Display");
        label(root, "Brightness", fCaption(), kText2);
        lv_obj_set_pos(lv_obj_get_child(root, -1), 16, 56);
        value_ = label(root, "", fBody(), kText);
        lv_obj_align(value_, LV_ALIGN_TOP_RIGHT, -16, 54);
        lv_label_set_text_fmt(value_, "%u%%", s.displayBrightness);
        lv_obj_t* sl = lv_slider_create(root);
        styleSlider(sl, kText2);
        lv_obj_set_width(sl, 288);
        lv_obj_set_pos(sl, 16, 82);
        lv_slider_set_range(sl, 5, 100);
        lv_slider_set_value(sl, s.displayBrightness, LV_ANIM_OFF);
        lv_obj_add_event_cb(sl, onBrightness, LV_EVENT_ALL, this);

        label(root, "Dim and sleep after", fCaption(), kText2);
        lv_obj_set_pos(lv_obj_get_child(root, -1), 16, 110);
        static const uint16_t kOptions[] = {30, 60, 120, 300, 0};
        static const char* kNames[] = {"30s", "1m", "2m", "5m", "Never"};
        for (int k = 0; k < 5; ++k) {
            lv_obj_t* b = box(root);
            lv_obj_set_size(b, 54, 32);
            lv_obj_set_pos(b, 16 + k * 58, 132);
            lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_radius(b, 16, 0);
            const bool on = s.screenTimeoutSeconds == kOptions[k];
            lv_obj_set_style_bg_color(b, c(on ? kText2 : kSurface), 0);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_t* l = label(b, kNames[k], fCaption(), on ? kBg : kText);
            lv_obj_center(l);
            lv_obj_set_user_data(b, reinterpret_cast<void*>(intptr_t(kOptions[k])));
            lv_obj_add_event_cb(
                b,
                [](lv_event_t* e) {
                    haptic();
                    int v = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
                    saveSettings([](Settings& st, int x) { st.screenTimeoutSeconds = uint16_t(x); }, v);
                },
                LV_EVENT_CLICKED, nullptr);
        }
        lv_obj_t* note = label(root, "The screen dims first, then sleeps.\nTouch anywhere to wake it.", fCaption(), kMuted);
        lv_obj_set_pos(note, 16, 176);
    }

private:
    static void onBrightness(lv_event_t* e) {
        auto* p = static_cast<DisplayPage*>(lv_event_get_user_data(e));
        lv_obj_t* sl = lv_event_get_target_obj(e);
        const int v = lv_slider_get_value(sl);
        if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
            lv_label_set_text_fmt(p->value_, "%d%%", v);
            board().setBrightness(uint8_t(v));  // live preview, no flash write
        } else if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
            configService().mutate([&](AppConfig& c) {
                c.settings.displayBrightness = uint8_t(v);
                return true;
            });
            app().model().config->settings.displayBrightness = uint8_t(v);
        }
    }
    lv_obj_t* value_ = nullptr;
};

// ======================================================================== Wi-Fi

class WifiPage : public Page {
public:
    bool isRoot() const override { return false; }
    void build(lv_obj_t* root) override {
        detailHeader(root, "Wi-Fi");
        lv_obj_t* col = column(root, 48);
        info_ = label(col, "", fBody(), kText);
        lv_obj_set_width(info_, 288);
        lv_obj_t* choose = pill(col, HD_ICON_WIFI, "Choose network", 160, 34);
        lv_obj_add_event_cb(choose, [](lv_event_t*) { haptic(); navigate(PageId::WifiSetup); }, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* help = label(col,
                               "Home Deck only needs your local network.\n"
                               "Internet access is optional.",
                               fCaption(), kText2);
        lv_obj_set_width(help, 288);
        lv_obj_t* retry = pill(col, HD_ICON_REFRESH_CW, "Reconnect", 120, 32);
        lv_obj_add_event_cb(
            retry,
            [](lv_event_t*) {
                haptic();
                app().reconnectWifi();
                toast("Reconnecting to Wi-Fi", true);
            },
            LV_EVENT_CLICKED, nullptr);
        refresh();
    }
    void tick(uint32_t now) override {
        if (now - last_ > 1000) {
            last_ = now;
            refresh();
        }
    }

private:
    void refresh() {
        const UiModel& m = model();
        if (!m.wifiConfigured) {
            lv_label_set_text(info_, "No network configured");
        } else if (m.wifiUp) {
            lv_label_set_text_fmt(info_, "Connected to %s\nIP %s  \xE2\x80\xA2  signal %d dBm", m.ssid, m.ip, m.rssi);
        } else if (m.wifiError[0]) {
            lv_label_set_text_fmt(info_, "Can't join %s\n%s", m.ssid, m.wifiError);
        } else {
            lv_label_set_text_fmt(info_, "Connecting to %s...", m.ssid);
        }
        lv_obj_set_style_text_color(info_, c(!m.wifiUp && m.wifiError[0] ? kError : kText), 0);
    }
    lv_obj_t* info_ = nullptr;
    uint32_t last_ = 0;
};

// ======================================================================== Devices

class DevicesPage : public Page {
public:
    bool isRoot() const override { return false; }
    void build(lv_obj_t* root) override {
        detailHeader(root, "Devices");
        lv_obj_t* col = column(root, 46);
        const UiModel& m = model();
        for (uint8_t i = 0; i < m.config->deviceCount; ++i) {
            const DeviceConfig& d = m.config->devices[i];
            lv_obj_t* row = surface(col, 296, 50, 12);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t* ic = icon(row, glyphFor(d.type), &hd_icons_20, accentFor(d.type));
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
            lv_obj_t* name = label(row, d.name, fBody(), kText);
            oneLine(name, 150);
            lv_obj_align(name, LV_ALIGN_TOP_LEFT, 44, 7);
            char sub[48];
            if (d.driver == DriverType::IR) {
                snprintf(sub, sizeof(sub), "Infrared remote");
            } else {
                snprintf(sub, sizeof(sub), "%s %s \xE2\x80\xA2 %s", d.driver == DriverType::Shelly ? "Shelly Gen" : "Tuya",
                         d.protocolVersion[0] ? d.protocolVersion : "?", d.host[0] ? d.host : "no address");
            }
            lv_obj_t* s = label(row, sub, fCaption(), kMuted);
            lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 44, -7);
            dots_[i] = box(row);
            lv_obj_set_size(dots_[i], 8, 8);
            lv_obj_set_style_radius(dots_[i], 4, 0);
            lv_obj_set_style_bg_opa(dots_[i], LV_OPA_COVER, 0);
            lv_obj_align(dots_[i], LV_ALIGN_RIGHT_MID, -30, 0);
            lv_obj_t* ch = icon(row, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
            lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -10, 0);
            lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(
                row,
                [](lv_event_t* e) {
                    haptic();
                    navigate(PageId::DeviceInfo, int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e)))));
                },
                LV_EVENT_CLICKED, nullptr);
            onState(i);
        }
        lv_obj_t* add = listRow(col, HD_ICON_PLUS, kSuccess, "Add device", nullptr, true);
        lv_obj_add_event_cb(add, [](lv_event_t*) { haptic(); navigate(PageId::AddDevice); }, LV_EVENT_CLICKED, nullptr);
    }
    void onState(int i) override {
        if (i < 0 || i >= int(kMaxDevices) || !dots_[i]) return;
        const ConnectionState s = model().states[i].connection;
        lv_obj_set_style_bg_color(dots_[i],
                                  c(s == ConnectionState::Online       ? kSuccess
                                    : s == ConnectionState::Connecting ? kMuted
                                    : s == ConnectionState::Offline    ? kError
                                                                       : kWarning),
                                  0);
    }

private:
    lv_obj_t* dots_[kMaxDevices] = {};
};

class DeviceInfoPage : public Page {
public:
    explicit DeviceInfoPage(int i) : idx_(i) {}
    bool isRoot() const override { return false; }
    void build(lv_obj_t* root) override {
        const DeviceConfig& d = model().config->devices[idx_];
        detailHeader(root, d.name);
        lv_obj_t* col = column(root, 46);
        details_ = label(col, "", fCaption(), kText2);
        lv_obj_set_width(details_, 288);
        lv_obj_set_style_text_line_space(details_, 3, 0);

        lv_obj_t* actions = box(col);
        lv_obj_set_size(actions, 296, 34);
        lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(actions, 6, 0);
        lv_obj_t* test = pill(actions, HD_ICON_ACTIVITY, "Test", 94, 32);
        lv_obj_add_event_cb(test, onTest, LV_EVENT_CLICKED, this);
        lv_obj_t* redisc = pill(actions, HD_ICON_REFRESH_CW, "Rediscover", 120, 32);
        lv_obj_add_event_cb(redisc, onRediscover, LV_EVENT_CLICKED, this);
        lv_obj_t* remove = pill(actions, HD_ICON_TRASH_2, nullptr, 50, 32);
        lv_obj_set_style_text_color(lv_obj_get_child(remove, 0), c(kError), 0);
        lv_obj_add_event_cb(remove, onRemove, LV_EVENT_CLICKED, this);
        refresh();
    }
    void onState(int i) override {
        if (i == idx_) refresh();
    }
    void tick(uint32_t now) override {
        if (now - last_ > 1000) {
            last_ = now;
            refresh();
        }
    }

private:
    void refresh() {
        const DeviceConfig& d = model().config->devices[idx_];
        const DeviceState& s = model().states[idx_];
        char seen[24];
        if (s.lastSeenMs) {
            snprintf(seen, sizeof(seen), "%lus ago", (unsigned long)((millis() - s.lastSeenMs) / 1000));
        } else {
            snprintf(seen, sizeof(seen), "never");
        }
        lv_label_set_text_fmt(details_,
                              "Status    %s\nType      %s (%s)\nDriver    %s %s\nAddress   %s:%u\n"
                              "Device ID %s\nLast seen %s  \xE2\x80\xA2  %u ms\n%s%s",
                              connectionLabel(s), toString(d.type), d.profile,
                              d.driver == DriverType::IR ? "Infrared" : d.driver == DriverType::Shelly ? "Shelly Gen" : "Tuya LAN",
                              d.protocolVersion[0] ? d.protocolVersion : "?", d.host[0] ? d.host : "-", d.port, d.id,
                              seen, s.latencyMs, s.lastError[0] ? "Last error: " : "", s.lastError);
    }
    static void onTest(lv_event_t* e) {
        auto* p = static_cast<DeviceInfoPage*>(lv_event_get_user_data(e));
        haptic();
        sendCommand(p->idx_, CommandType::Refresh);
        toast("Status requested", true);
    }
    static void onRediscover(lv_event_t* e) {
        auto* p = static_cast<DeviceInfoPage*>(lv_event_get_user_data(e));
        haptic();
        sendCommand(p->idx_, CommandType::Rediscover);
    }
    static void onRemove(lv_event_t* e) {
        auto* p = static_cast<DeviceInfoPage*>(lv_event_get_user_data(e));
        haptic();
        lv_obj_t* mb = lv_msgbox_create(nullptr);
        lv_msgbox_add_title(mb, "Remove device?");
        lv_msgbox_add_text(mb, "Its configuration and local key are deleted from Home Deck. The device itself is not changed.");
        lv_obj_t* cancel = lv_msgbox_add_footer_button(mb, "Cancel");
        lv_obj_t* ok = lv_msgbox_add_footer_button(mb, "Remove");
        lv_obj_set_style_bg_color(ok, c(kError), 0);
        lv_obj_set_width(mb, 280);
        lv_obj_add_event_cb(cancel, [](lv_event_t* ev) { lv_msgbox_close(static_cast<lv_obj_t*>(lv_event_get_user_data(ev))); },
                            LV_EVENT_CLICKED, mb);
        lv_obj_set_user_data(ok, reinterpret_cast<void*>(intptr_t(p->idx_)));
        lv_obj_add_event_cb(
            ok,
            [](lv_event_t* ev) {
                lv_obj_t* box = static_cast<lv_obj_t*>(lv_event_get_user_data(ev));
                const int idx = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(ev))));
                char id[kIdLen], ref[kIdLen];
                copyStr(id, model().config->devices[idx].id);
                copyStr(ref, model().config->devices[idx].credentialRef);
                lv_msgbox_close(box);
                configService().mutate([&](AppConfig& cfg) { return cfg.removeDevice(id); });
                CredentialStore::removeKey(ref);
                IrStore::removeRemote(id);
                toast("Device removed", true);
                app().reloadConfig();
            },
            LV_EVENT_CLICKED, mb);
    }
    int idx_;
    lv_obj_t* details_ = nullptr;
    uint32_t last_ = 0;
};

// ======================================================================== About

class AboutPage : public Page {
public:
    bool isRoot() const override { return false; }
    void build(lv_obj_t* root) override {
        detailHeader(root, "About & diagnostics");
        lv_obj_t* col = column(root, 46);
        info_ = label(col, "", fCaption(), kText2);
        lv_obj_set_width(info_, 288);
        lv_obj_set_style_text_line_space(info_, 3, 0);
        lv_obj_t* reset = pill(col, HD_ICON_TRASH_2, "Reset configuration", 190, 32);
        lv_obj_set_style_text_color(lv_obj_get_child(reset, 0), c(kError), 0);
        lv_obj_add_event_cb(reset, onReset, LV_EVENT_CLICKED, nullptr);
        refresh();
    }
    void tick(uint32_t now) override {
        if (now - last_ > 1000) {
            last_ = now;
            refresh();
        }
    }

private:
    void refresh() {
        const UiModel& m = model();
        const uint32_t up = millis() / 1000;
        lv_label_set_text_fmt(info_,
                              "Home Deck %s\n%s \xE2\x80\xA2 %s\nMAC %s\nWi-Fi %s %s (%d dBm)\n"
                              "Uptime %luh %02lum %02lus\nHeap %u KB free (min %u KB)\nPSRAM %u KB free\n"
                              "Battery %d%%%s\nDevices %u \xE2\x80\xA2 events dropped %u\n\n"
                              "Open source, local-first. No cloud required.",
                              HD_VERSION, board().boardName(), board().pmicName(), board().macAddress(),
                              m.wifiUp ? "up" : "down", m.ip, m.rssi, (unsigned long)(up / 3600),
                              (unsigned long)((up / 60) % 60), (unsigned long)(up % 60),
                              unsigned(ESP.getFreeHeap() / 1024), unsigned(ESP.getMinFreeHeap() / 1024),
                              unsigned(ESP.getFreePsram() / 1024), board().batteryLevel(),
                              board().charging() ? " (charging)" : "", m.config->deviceCount,
                              unsigned(app().droppedEvents()));
    }
    static void onReset(lv_event_t*) {
        haptic();
        lv_obj_t* mb = lv_msgbox_create(nullptr);
        lv_msgbox_add_title(mb, "Reset Home Deck?");
        lv_msgbox_add_text(mb, "Erases Wi-Fi, devices, keys and scenes from this controller, then restarts.");
        lv_obj_t* cancel = lv_msgbox_add_footer_button(mb, "Cancel");
        lv_obj_t* ok = lv_msgbox_add_footer_button(mb, "Erase");
        lv_obj_set_style_bg_color(ok, c(kError), 0);
        lv_obj_set_width(mb, 280);
        lv_obj_add_event_cb(cancel, [](lv_event_t* ev) { lv_msgbox_close(static_cast<lv_obj_t*>(lv_event_get_user_data(ev))); },
                            LV_EVENT_CLICKED, mb);
        lv_obj_add_event_cb(
            ok,
            [](lv_event_t*) {
                configService().factoryReset();
                CredentialStore::clearAll();
                WifiStore::clear();
                delay(100);
                ESP.restart();
            },
            LV_EVENT_CLICKED, nullptr);
    }
    lv_obj_t* info_ = nullptr;
    uint32_t last_ = 0;
};

// ======================================================================== Setup

class SetupPage : public Page {
public:
    bool isRoot() const override { return false; }
    bool showsStatusBar() const override { return false; }
    void build(lv_obj_t* root) override {
        lv_obj_t* col = box(root);
        lv_obj_set_size(col, kScreenW, kScreenH);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 6, 0);
        lv_obj_t* mark = iconCircle(col, 56, HD_ICON_HOUSE_WIFI, &hd_icons_32);
        lv_obj_set_style_bg_color(mark, c(kLight), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(mark, 0), c(kBg), 0);
        label(col, "Welcome to Home Deck", fHeading(), kText);
        lv_obj_t* steps = label(col, "Let's connect to your home Wi-Fi.\nEverything stays on your local network.",
                                fCaption(), kText2);
        lv_obj_set_style_text_align(steps, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* start = pill(col, HD_ICON_WIFI, "Set up Wi-Fi", 170, 38);
        lv_obj_set_style_bg_color(start, c(kLight), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(start, 0), c(kBg), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(start, 1), c(kBg), 0);
        lv_obj_set_style_text_font(lv_obj_get_child(start, 1), fBody(), 0);
        lv_obj_set_style_margin_top(start, 6, 0);
        lv_obj_add_event_cb(start, [](lv_event_t*) { haptic(); navigate(PageId::WifiSetup); }, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* skip = label(col, "Skip for now", fCaption(), kMuted);
        lv_obj_add_flag(skip, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(skip, 10);
        lv_obj_add_event_cb(skip, [](lv_event_t*) { haptic(); replace(PageId::Home); }, LV_EVENT_CLICKED, nullptr);
        char foot[48];
        snprintf(foot, sizeof(foot), "v%s  \xE2\x80\xA2  %s", HD_VERSION, board().macAddress());
        label(col, foot, fCaption(), kMuted);
        board().led(LedSignal::Setup);
    }
    ~SetupPage() override { board().led(LedSignal::Off); }
};

}  // namespace

Page* createPage(PageId id, int arg) {
    switch (id) {
        case PageId::Home: return createHomePage();
        case PageId::Scenes: return new ScenesPage();
        case PageId::Settings: return new SettingsPage();
        case PageId::Light: return createLightPage(arg);
        case PageId::Fan: return createFanPage(arg);
        case PageId::Devices: return new DevicesPage();
        case PageId::DeviceInfo: return new DeviceInfoPage(arg);
        case PageId::Display: return new DisplayPage();
        case PageId::About: return new AboutPage();
        case PageId::Setup: return new SetupPage();
        case PageId::AddDevice: return createAddDevicePage();
        case PageId::SmartLifeImport: return createImportPage();
        case PageId::Plug: return createPlugPage(arg);
        case PageId::AddShelly: return createAddShellyPage();
        case PageId::Remote: return createRemotePage(arg);
        case PageId::AddRemote: return createAddRemotePage();
        case PageId::Wifi: return new WifiPage();
        case PageId::WifiSetup: return createWifiSetupPage();
#if HD_VOICE
        case PageId::VoiceListen:
        case PageId::Voice:
        case PageId::VoiceWord:
        case PageId::VoiceTeach:
        case PageId::VoiceRename:
        case PageId::VoiceWake: return createVoicePage(id, arg);
#else
        case PageId::VoiceListen:
        case PageId::Voice:
        case PageId::VoiceWord:
        case PageId::VoiceTeach:
        case PageId::VoiceRename:
        case PageId::VoiceWake: break;  // voice build only
#endif
    }
    return createHomePage();
}

}  // namespace ui
}  // namespace hd
