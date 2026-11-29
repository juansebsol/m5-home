// Individual light and fan control screens.
//
// Sliders send at most one update every 250 ms while dragging plus the final
// value on release, and are never moved by incoming state while the user is
// touching them.
#include <Arduino.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ui/UiInternal.h"

namespace hd {
namespace ui {

using namespace theme;

namespace {

constexpr uint32_t kThrottleMs = 250;

// Shared header: back, name + connection line, power switch.
struct Header {
    lv_obj_t* name = nullptr;
    lv_obj_t* status = nullptr;
    lv_obj_t* power = nullptr;
};

Header buildHeader(lv_obj_t* root, int index, uint32_t accent) {
    Header h;
    const DeviceConfig& d = model().config->devices[index];
    lv_obj_t* bar = box(root);
    lv_obj_set_size(bar, kScreenW, 46);
    lv_obj_t* backBtn = backButton(bar);
    lv_obj_align(backBtn, LV_ALIGN_LEFT_MID, 4, 0);
    lv_obj_add_event_cb(
        backBtn,
        [](lv_event_t*) {
            haptic();
            back();
        },
        LV_EVENT_CLICKED, nullptr);
    h.name = label(bar, d.name, fTitle(), kText);
    oneLine(h.name, 180);
    lv_obj_align(h.name, LV_ALIGN_TOP_LEFT, 48, 5);
    h.status = label(bar, "", fCaption(), kMuted);
    lv_obj_align(h.status, LV_ALIGN_TOP_LEFT, 48, 26);
    h.power = lv_switch_create(bar);
    styleSwitch(h.power, accent);
    lv_obj_align(h.power, LV_ALIGN_RIGHT_MID, -kPad, 0);
    return h;
}

void updateHeader(Header& h, int index) {
    const DeviceState& s = model().states[index];
    if (s.connection == ConnectionState::Online && s.latencyMs) {
        lv_label_set_text_fmt(h.status, "Online \xE2\x80\xA2 %u ms", s.latencyMs);
    } else {
        lv_label_set_text(h.status, connectionLabel(s));
    }
    const uint32_t col = s.connection == ConnectionState::Online       ? kSuccess
                         : s.connection == ConnectionState::Offline    ? kError
                         : s.connection == ConnectionState::Connecting ? kMuted
                                                                       : kWarning;
    lv_obj_set_style_text_color(h.status, c(col), 0);
    lv_obj_set_state(h.power, LV_STATE_CHECKED, s.known && s.power);
}

lv_obj_t* sectionLabel(lv_obj_t* parent, const char* text, int y) {
    lv_obj_t* l = label(parent, text, fCaption(), kText2);
    lv_obj_set_pos(l, 16, y);
    return l;
}

lv_obj_t* chip(lv_obj_t* parent, const char* text, int w, int h, uint32_t dot) {
    lv_obj_t* b = box(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_bg_color(b, c(kSurface), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, c(kRaised), LV_STATE_PRESSED);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 6, 0);
    if (dot) {
        lv_obj_t* d = box(b);
        lv_obj_set_size(d, 8, 8);
        lv_obj_set_style_radius(d, 4, 0);
        lv_obj_set_style_bg_color(d, c(dot), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    }
    lv_obj_t* l = label(b, text, fCaption(), kText);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return b;
}

// ======================================================================== Light

const uint32_t kTempStops[] = {0xF2A85C, 0xFBE3C0, 0xEEF4FF, 0xBFDDFF};
const uint32_t kHueStops[] = {0xFF3B30, 0xFFCC00, 0x34C759, 0x00C7FF, 0x007AFF, 0xAF52DE, 0xFF2D95, 0xFF3B30};

struct ColorPreset {
    uint16_t hue;
    uint32_t swatch;
};
const ColorPreset kColorPresets[] = {{0, 0xFF453A}, {28, 0xFF9F0A}, {50, 0xFFD60A},
                                     {130, 0x30D158}, {215, 0x0A84FF}, {280, 0xBF5AF2}};

class LightPage : public Page {
public:
    explicit LightPage(int index) : idx_(index) {}
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        root_ = root;
        const uint32_t caps = model().caps[idx_];
        header_ = buildHeader(root, idx_, kLight);
        lv_obj_add_event_cb(header_.power, onPower, LV_EVENT_VALUE_CHANGED, this);

        // White / Colour segmented control.
        if (caps & cap::Color) {
            lv_obj_t* seg = box(root);
            lv_obj_set_size(seg, 200, 32);
            lv_obj_align(seg, LV_ALIGN_TOP_MID, 0, 50);
            lv_obj_set_style_radius(seg, 16, 0);
            lv_obj_set_style_bg_color(seg, c(kSurface), 0);
            lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
            lv_obj_set_style_pad_all(seg, 3, 0);
            const char* glyphs[2] = {HD_ICON_SUN, HD_ICON_PALETTE};
            const char* names[2] = {"White", "Colour"};
            for (int k = 0; k < 2; ++k) {
                lv_obj_t* b = box(seg);
                segBtns_[k] = b;
                lv_obj_set_size(b, 97, 26);
                lv_obj_align(b, k == 0 ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, 0, 0);
                lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_set_style_radius(b, 13, 0);
                lv_obj_set_style_bg_color(b, c(kRaised), 0);
                lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
                lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
                lv_obj_set_style_pad_column(b, 6, 0);
                icon(b, glyphs[k], &hd_icons_16, kMuted);
                label(b, names[k], fCaption(), kMuted);
                lv_obj_add_event_cb(b, k == 0 ? onWhite : onColour, LV_EVENT_CLICKED, this);
            }
        }

        // Brightness
        sectionLabel(root, "Brightness", 92);
        brightValue_ = label(root, "", fBody(), kText);
        lv_obj_align(brightValue_, LV_ALIGN_TOP_RIGHT, -16, 90);
        bright_ = lv_slider_create(root);
        styleSlider(bright_, kLight);
        lv_obj_set_width(bright_, 288);
        lv_obj_set_pos(bright_, 16, 116);
        lv_slider_set_range(bright_, 1, 100);
        lv_obj_add_event_cb(bright_, onBrightness, LV_EVENT_ALL, this);

        modeBox_ = box(root);
        lv_obj_set_pos(modeBox_, 0, 132);
        lv_obj_set_size(modeBox_, kScreenW, lv_obj_get_height(root) - 132);
        shownMode_ = LightMode::Unknown;
        update();
    }

    void onState(int i) override {
        if (i == idx_) update();
    }

    void tick(uint32_t) override { updateHeader(header_, idx_); }

private:
    void buildWhite() {
        lv_obj_clean(modeBox_);
        colorSwatches_[0] = nullptr;
        sectionLabel(modeBox_, "Temperature", 8);
        tempValue_ = label(modeBox_, "", fCaption(), kText2);
        lv_obj_align(tempValue_, LV_ALIGN_TOP_RIGHT, -16, 8);
        temp_ = lv_slider_create(modeBox_);
        styleSlider(temp_, kLight);
        setGradientTrack(temp_, kTempStops, 4);
        lv_obj_set_width(temp_, 288);
        lv_obj_set_pos(temp_, 16, 32);
        lv_slider_set_range(temp_, 0, 100);
        lv_obj_add_event_cb(temp_, onTemp, LV_EVENT_ALL, this);

        struct P { const char* name; uint8_t value; uint32_t dot; } presets[3] = {
            {"Warm", 0, 0xF2A85C}, {"Natural", 50, 0xFBE3C0}, {"Daylight", 100, 0xBFDDFF}};
        for (int k = 0; k < 3; ++k) {
            lv_obj_t* ch = chip(modeBox_, presets[k].name, 92, 30, presets[k].dot);
            lv_obj_set_pos(ch, 16 + k * 98, 52);
            lv_obj_set_user_data(ch, reinterpret_cast<void*>(intptr_t(presets[k].value)));
            lv_obj_add_event_cb(ch, onTempPreset, LV_EVENT_CLICKED, this);
        }
    }

    void buildColour() {
        lv_obj_clean(modeBox_);
        temp_ = nullptr;
        sectionLabel(modeBox_, "Colour", 8);
        hueDot_ = box(modeBox_);
        lv_obj_set_size(hueDot_, 12, 12);
        lv_obj_set_style_radius(hueDot_, 6, 0);
        lv_obj_set_style_bg_opa(hueDot_, LV_OPA_COVER, 0);
        lv_obj_align(hueDot_, LV_ALIGN_TOP_RIGHT, -16, 9);
        hue_ = lv_slider_create(modeBox_);
        styleSlider(hue_, kLight);
        setGradientTrack(hue_, kHueStops, 8);
        lv_obj_set_width(hue_, 288);
        lv_obj_set_pos(hue_, 16, 32);
        lv_slider_set_range(hue_, 0, 359);
        lv_obj_add_event_cb(hue_, onHue, LV_EVENT_ALL, this);
        for (int k = 0; k < 6; ++k) {
            lv_obj_t* sw = box(modeBox_);
            colorSwatches_[k] = sw;
            lv_obj_set_size(sw, 30, 30);
            lv_obj_set_pos(sw, 22 + k * 48, 50);
            lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_ext_click_area(sw, 6);
            lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(sw, c(kColorPresets[k].swatch), 0);
            lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(sw, c(kText), 0);
            lv_obj_set_user_data(sw, reinterpret_cast<void*>(intptr_t(k)));
            lv_obj_add_event_cb(sw, onColorPreset, LV_EVENT_CLICKED, this);
        }
    }

    void update() {
        const DeviceState& s = model().states[idx_];
        updateHeader(header_, idx_);
        const LightMode mode = s.mode == LightMode::Colour ? LightMode::Colour : LightMode::White;
        if (mode != shownMode_) {
            shownMode_ = mode;
            mode == LightMode::Colour ? buildColour() : buildWhite();
        }
        for (int k = 0; k < 2 && segBtns_[k]; ++k) {
            const bool active = (k == 1) == (mode == LightMode::Colour) && s.known;
            lv_obj_set_style_bg_opa(segBtns_[k], active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            for (uint32_t ch = 0; ch < lv_obj_get_child_count(segBtns_[k]); ++ch) {
                lv_obj_set_style_text_color(lv_obj_get_child(segBtns_[k], ch), c(active ? kLight : kMuted), 0);
            }
        }
        if (!draggingBright_) {
            lv_slider_set_value(bright_, s.brightness ? s.brightness : 1, LV_ANIM_OFF);
            lv_label_set_text_fmt(brightValue_, "%u%%", s.brightness);
        }
        if (temp_ && !draggingTemp_) {
            lv_slider_set_value(temp_, s.colorTemp, LV_ANIM_OFF);
            setTempLabel(s.colorTemp);
        }
        if (hue_ && !draggingHue_) {
            lv_slider_set_value(hue_, s.hue, LV_ANIM_OFF);
            setHueDot(s.hue);
        }
        if (colorSwatches_[0]) {
            for (int k = 0; k < 6; ++k) {
                const int diff = abs(int(kColorPresets[k].hue) - int(s.hue));
                lv_obj_set_style_border_width(colorSwatches_[k], (diff < 6 || diff > 354) ? 2 : 0, 0);
            }
        }
        const bool dim = !(s.known && s.power);
        lv_obj_set_style_opa(bright_, dim ? LV_OPA_60 : LV_OPA_COVER, 0);
    }

    void setTempLabel(int v) {
        lv_label_set_text(tempValue_, v < 34 ? "Warm" : (v < 67 ? "Natural" : "Cool"));
    }

    void setHueDot(int h) {
        uint8_t r, g, b;
        hsvToRgbUi(uint16_t(h), r, g, b);
        lv_obj_set_style_bg_color(hueDot_, lv_color_make(r, g, b), 0);
    }

    static void hsvToRgbUi(uint16_t h, uint8_t& r, uint8_t& g, uint8_t& b) {
        lv_color_t col = lv_color_hsv_to_rgb(h, 100, 100);
        r = col.red;
        g = col.green;
        b = col.blue;
    }

    // Slider helper: throttled while dragging, final value on release.
    bool sliderEvent(lv_event_t* e, bool& dragging, uint32_t& lastSent, int& outValue) {
        const lv_event_code_t code = lv_event_get_code(e);
        lv_obj_t* s = lv_event_get_target_obj(e);
        outValue = lv_slider_get_value(s);
        if (code == LV_EVENT_PRESSED) {
            dragging = true;
            return false;
        }
        if (code == LV_EVENT_VALUE_CHANGED) {
            const uint32_t now = millis();
            if (now - lastSent >= kThrottleMs) {
                lastSent = now;
                return true;
            }
            return false;
        }
        if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
            dragging = false;
            lastSent = millis();
            return true;
        }
        return false;
    }

    static void onPower(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        haptic();
        sendCommand(p->idx_, CommandType::SetPower, lv_obj_has_state(p->header_.power, LV_STATE_CHECKED) ? 1 : 0);
    }
    static void onWhite(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        haptic();
        sendCommand(p->idx_, CommandType::SetWhiteMode);
    }
    static void onColour(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        const DeviceState& s = model().states[p->idx_];
        haptic();
        sendCommand(p->idx_, CommandType::SetColor, s.brightness ? s.brightness : 100, s.hue,
                    s.saturation ? s.saturation : 100);
    }
    static void onBrightness(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        int v;
        bool send = p->sliderEvent(e, p->draggingBright_, p->lastBright_, v);
        if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) lv_label_set_text_fmt(p->brightValue_, "%d%%", v);
        if (send) sendCommand(p->idx_, CommandType::SetBrightness, v);
    }
    static void onTemp(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        int v;
        bool send = p->sliderEvent(e, p->draggingTemp_, p->lastTemp_, v);
        if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) p->setTempLabel(v);
        if (send) sendCommand(p->idx_, CommandType::SetColorTemp, v);
    }
    static void onHue(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        int v;
        bool send = p->sliderEvent(e, p->draggingHue_, p->lastHue_, v);
        if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) p->setHueDot(v);
        if (send) {
            const DeviceState& s = model().states[p->idx_];
            sendCommand(p->idx_, CommandType::SetColor, s.brightness ? s.brightness : 100, uint16_t(v), 100);
        }
    }
    static void onTempPreset(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        haptic();
        int v = int(intptr_t(lv_obj_get_user_data(lv_event_get_target_obj(e))));
        sendCommand(p->idx_, CommandType::SetColorTemp, v);
    }
    static void onColorPreset(lv_event_t* e) {
        auto* p = static_cast<LightPage*>(lv_event_get_user_data(e));
        haptic();
        int k = int(intptr_t(lv_obj_get_user_data(lv_event_get_target_obj(e))));
        const DeviceState& s = model().states[p->idx_];
        sendCommand(p->idx_, CommandType::SetColor, s.brightness ? s.brightness : 100, kColorPresets[k].hue, 100);
    }

    int idx_;
    lv_obj_t* root_ = nullptr;
    Header header_;
    lv_obj_t* segBtns_[2] = {};
    lv_obj_t* bright_ = nullptr;
    lv_obj_t* brightValue_ = nullptr;
    lv_obj_t* modeBox_ = nullptr;
    lv_obj_t* temp_ = nullptr;
    lv_obj_t* tempValue_ = nullptr;
    lv_obj_t* hue_ = nullptr;
    lv_obj_t* hueDot_ = nullptr;
    lv_obj_t* colorSwatches_[6] = {};
    LightMode shownMode_ = LightMode::Unknown;
    bool draggingBright_ = false, draggingTemp_ = false, draggingHue_ = false;
    uint32_t lastBright_ = 0, lastTemp_ = 0, lastHue_ = 0;
};

// ======================================================================== Fan

class FanPage : public Page {
public:
    explicit FanPage(int index) : idx_(index) {}
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        const UiModel& m = model();
        const uint32_t caps = m.caps[idx_];
        const ProfileParams& p = m.config->devices[idx_].params;
        header_ = buildHeader(root, idx_, kFan);
        lv_obj_add_event_cb(header_.power, onPower, LV_EVENT_VALUE_CHANGED, this);

        lv_obj_t* body = box(root);
        lv_obj_set_pos(body, 0, 46);
        lv_obj_set_size(body, kScreenW, lv_obj_get_height(root) - 46);
        lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(body, 6, 0);
        lv_obj_set_style_pad_bottom(body, 0, 0);
        makeScrollable(body);

        // Hero: fan glyph and current speed.
        lv_obj_t* hero = box(body);
        lv_obj_set_size(hero, 288, 44);
        heroCircle_ = iconCircle(hero, 40, HD_ICON_FAN, &hd_icons_24);
        lv_obj_align(heroCircle_, LV_ALIGN_LEFT_MID, 0, 0);
        heroTitle_ = label(hero, "", fCaption(), kText2);
        lv_obj_align(heroTitle_, LV_ALIGN_TOP_LEFT, 52, 1);
        heroValue_ = label(hero, "", fHeading(), kText);
        lv_obj_align(heroValue_, LV_ALIGN_TOP_LEFT, 52, 18);

        if (caps & cap::FanSpeed) {
            speedCount_ = p.speedIsEnum ? p.speeds.count : uint8_t(p.speedMax - p.speedMin + 1);
            if (speedCount_ > 10) speedCount_ = 10;
            lv_obj_t* row = box(body);
            lv_obj_set_size(row, 288, 38);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
            lv_obj_set_style_pad_column(row, 6, 0);
            const int w = (288 - (speedCount_ - 1) * 6) / speedCount_;
            for (uint8_t k = 0; k < speedCount_; ++k) {
                lv_obj_t* b = box(row);
                speedBtns_[k] = b;
                lv_obj_set_size(b, w, 38);
                lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_set_style_radius(b, 10, 0);
                lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
                lv_obj_t* l = label(b, "", fTitle(), kText);
                lv_label_set_text_fmt(l, "%u", k + 1);
                lv_obj_center(l);
                lv_obj_set_user_data(b, reinterpret_cast<void*>(intptr_t(k + 1)));
                lv_obj_add_event_cb(b, onSpeed, LV_EVENT_CLICKED, this);
            }
        }
        if ((caps & cap::FanMode) && p.modes.count <= kMaxModeButtons) {
            // Few modes: one tap each, styled like the speed buttons.
            modeCount_ = p.modes.count;
            lv_obj_t* row = box(body);
            lv_obj_set_size(row, 288, 32);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
            lv_obj_set_style_pad_column(row, 6, 0);
            const int w = (288 - (modeCount_ - 1) * 6) / modeCount_;
            for (uint8_t k = 0; k < modeCount_; ++k) {
                lv_obj_t* b = box(row);
                modeBtns_[k] = b;
                lv_obj_set_size(b, w, 32);
                lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_set_style_radius(b, 10, 0);
                lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
                lv_obj_t* l = label(b, p.modes.labels[k], fBody(), kText);
                oneLine(l, w - 6);
                lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
                lv_obj_center(l);
                lv_obj_set_user_data(b, reinterpret_cast<void*>(intptr_t(k)));
                lv_obj_add_event_cb(b, onModeBtn, LV_EVENT_CLICKED, this);
            }
        } else if (caps & cap::FanMode) {
            lv_obj_t* row = settingRow(body, HD_ICON_WIND, "Mode");
            mode_ = makeDropdown(row, p.modes);
            lv_obj_add_event_cb(mode_, onMode, LV_EVENT_VALUE_CHANGED, this);
        }
        if (caps & cap::Oscillation) {
            lv_obj_t* row = settingRow(body, HD_ICON_ARROW_LEFT_RIGHT, "Oscillation");
            osc_ = lv_switch_create(row);
            styleSwitch(osc_, kFan);
            lv_obj_align(osc_, LV_ALIGN_RIGHT_MID, -10, 0);
            lv_obj_add_event_cb(osc_, onOsc, LV_EVENT_VALUE_CHANGED, this);
        }
        if (caps & cap::Timer) {
            lv_obj_t* row = settingRow(body, HD_ICON_TIMER, "Timer");
            timer_ = makeDropdown(row, p.timers);
            lv_obj_add_event_cb(timer_, onTimer, LV_EVENT_VALUE_CHANGED, this);
        }
        if (!(caps & (cap::FanSpeed | cap::Oscillation | cap::FanMode | cap::Timer))) {
            lv_obj_t* hint = label(body, "Only power control is mapped for this fan.\nSee docs/device-profiles.md.",
                                   fCaption(), kMuted);
            lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        }
        update();
    }

    void onState(int i) override {
        if (i == idx_) update();
    }
    void tick(uint32_t) override { updateHeader(header_, idx_); }

private:
    lv_obj_t* settingRow(lv_obj_t* parent, const char* glyph, const char* text) {
        lv_obj_t* row = surface(parent, 288, 38, 10);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t* i = icon(row, glyph, &hd_icons_20, kFan);
        lv_obj_align(i, LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_t* l = label(row, text, fBody(), kText);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 42, 0);
        return row;
    }

    lv_obj_t* makeDropdown(lv_obj_t* row, const EnumMapping& m) {
        char opts[kMaxEnum * (kEnumValueLen + 1)] = {};
        for (uint8_t k = 0; k < m.count; ++k) {
            if (k) strcat(opts, "\n");
            strcat(opts, m.labels[k]);
        }
        lv_obj_t* dd = lv_dropdown_create(row);
        lv_dropdown_set_options(dd, opts);
        lv_obj_set_size(dd, 130, 32);
        lv_obj_align(dd, LV_ALIGN_RIGHT_MID, -6, 0);
        lv_obj_set_style_bg_color(dd, c(kRaised), 0);
        lv_obj_set_style_border_width(dd, 0, 0);
        lv_obj_set_style_text_font(dd, fCaption(), 0);
        lv_obj_set_style_radius(dd, 8, 0);
        lv_obj_t* list = lv_dropdown_get_list(dd);
        lv_obj_set_style_bg_color(list, c(kRaised), 0);
        lv_obj_set_style_text_font(list, fBody(), 0);
        lv_obj_set_style_border_color(list, c(kBorder), 0);
        return dd;
    }

    void update() {
        const DeviceState& s = model().states[idx_];
        updateHeader(header_, idx_);
        const bool on = s.known && s.power;
        lv_obj_set_style_bg_color(heroCircle_, c(on ? kFan : kRaised), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(heroCircle_, 0), c(on ? kBg : kText2), 0);
        lv_label_set_text(heroTitle_, on ? "Running" : (s.known ? "Off" : connectionLabel(s)));
        if (speedCount_ && s.fanSpeed) {
            lv_label_set_text_fmt(heroValue_, "Speed %u of %u", s.fanSpeed, speedCount_);
        } else {
            lv_label_set_text(heroValue_, on ? "On" : "Standby");
        }
        for (uint8_t k = 0; k < speedCount_; ++k) {
            const bool active = s.fanSpeed == k + 1;
            lv_obj_set_style_bg_color(speedBtns_[k], c(active ? (on ? kFan : kBorder) : kSurface), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(speedBtns_[k], 0), c(active && on ? kBg : kText), 0);
        }
        if (osc_) lv_obj_set_state(osc_, LV_STATE_CHECKED, s.oscillation);
        if (mode_) lv_dropdown_set_selected(mode_, s.fanMode);
        for (uint8_t k = 0; k < modeCount_; ++k) {
            const bool active = s.known && s.fanMode == k;
            lv_obj_set_style_bg_color(modeBtns_[k], c(active ? (on ? kFan : kBorder) : kSurface), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(modeBtns_[k], 0), c(active && on ? kBg : kText), 0);
        }
        if (timer_) lv_dropdown_set_selected(timer_, s.timer);
    }

    static void onPower(lv_event_t* e) {
        auto* p = static_cast<FanPage*>(lv_event_get_user_data(e));
        haptic();
        sendCommand(p->idx_, CommandType::SetPower, lv_obj_has_state(p->header_.power, LV_STATE_CHECKED) ? 1 : 0);
    }
    static void onSpeed(lv_event_t* e) {
        auto* p = static_cast<FanPage*>(lv_event_get_user_data(e));
        haptic();
        int v = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        if (!model().states[p->idx_].power) sendCommand(p->idx_, CommandType::SetPower, 1);
        sendCommand(p->idx_, CommandType::SetFanSpeed, v);
    }
    static void onOsc(lv_event_t* e) {
        auto* p = static_cast<FanPage*>(lv_event_get_user_data(e));
        haptic();
        sendCommand(p->idx_, CommandType::SetOscillation, lv_obj_has_state(p->osc_, LV_STATE_CHECKED) ? 1 : 0);
    }
    static void onMode(lv_event_t* e) {
        auto* p = static_cast<FanPage*>(lv_event_get_user_data(e));
        sendCommand(p->idx_, CommandType::SetFanMode, int32_t(lv_dropdown_get_selected(p->mode_)));
    }
    static void onModeBtn(lv_event_t* e) {
        auto* p = static_cast<FanPage*>(lv_event_get_user_data(e));
        haptic();
        int v = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        if (!model().states[p->idx_].power) sendCommand(p->idx_, CommandType::SetPower, 1);
        sendCommand(p->idx_, CommandType::SetFanMode, v);
    }
    static void onTimer(lv_event_t* e) {
        auto* p = static_cast<FanPage*>(lv_event_get_user_data(e));
        sendCommand(p->idx_, CommandType::SetTimer, int32_t(lv_dropdown_get_selected(p->timer_)));
    }

    int idx_;
    Header header_;
    lv_obj_t* heroCircle_ = nullptr;
    lv_obj_t* heroTitle_ = nullptr;
    lv_obj_t* heroValue_ = nullptr;
    lv_obj_t* speedBtns_[10] = {};
    uint8_t speedCount_ = 0;
    lv_obj_t* osc_ = nullptr;
    lv_obj_t* mode_ = nullptr;
    static constexpr uint8_t kMaxModeButtons = 4;
    lv_obj_t* modeBtns_[kMaxModeButtons] = {};
    uint8_t modeCount_ = 0;
    lv_obj_t* timer_ = nullptr;
};

}  // namespace

Page* createLightPage(int index) { return new LightPage(index); }
Page* createFanPage(int index) { return new FanPage(index); }

}  // namespace ui
}  // namespace hd
