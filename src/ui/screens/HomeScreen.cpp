// Home dashboard: room header, All-off, and one card per device.
//
// Card anatomy (147 x 66): the round icon on the left is the power toggle;
// tapping anywhere else opens the device. Active lights glow amber, active
// fans glow blue, inactive devices stay neutral.
#include <Arduino.h>

#include <cstdio>

#include "ui/Ui.h"
#include "ui/UiInternal.h"

namespace hd {
namespace ui {

using namespace theme;

namespace {

constexpr int kCardH = 66;
constexpr int kGridPad = 10;

struct DeviceCard {
    int index = -1;
    lv_obj_t* card = nullptr;
    lv_obj_t* iconBtn = nullptr;
    lv_obj_t* iconGlyph = nullptr;
    lv_obj_t* name = nullptr;
    lv_obj_t* status = nullptr;
    lv_obj_t* spinner = nullptr;
    uint32_t lastTapMs = 0;
};

class HomePage : public Page {
public:
    int navIndex() const override { return 0; }

    void build(lv_obj_t* root) override {
        const UiModel& m = model();
        lv_obj_t* header = box(root);
        lv_obj_set_size(header, kScreenW, 40);
        lv_obj_t* title = label(header, m.config->settings.room, fHeading(), kText);
#if HD_VOICE
        oneLine(title, 150);  // room for the Listen button
#else
        oneLine(title, 190);
#endif
        lv_obj_align(title, LV_ALIGN_LEFT_MID, kPad, 0);

        if (m.config->deviceCount == 0) {
            buildEmpty(root);
            return;
        }

        lv_obj_t* allOff = pill(header, HD_ICON_POWER, "All off", 88, 30);
        lv_obj_align(allOff, LV_ALIGN_RIGHT_MID, -kGridPad, 0);
        lv_obj_add_event_cb(
            allOff,
            [](lv_event_t*) {
                haptic();
                app().runScene("all-off");
            },
            LV_EVENT_CLICKED, nullptr);
#if HD_VOICE
        // Voice build: Listen, one tap from the dashboard.
        lv_obj_t* mic = pill(header, HD_ICON_MIC, nullptr, 44, 30);
        lv_obj_set_style_text_color(lv_obj_get_child(mic, 0), c(kLight), 0);
        lv_obj_align_to(mic, allOff, LV_ALIGN_OUT_LEFT_MID, -6, 0);
        lv_obj_add_event_cb(
            mic,
            [](lv_event_t*) {
                haptic();
                navigate(PageId::VoiceListen, 1);
            },
            LV_EVENT_CLICKED, nullptr);
#endif

        lv_obj_t* grid = box(root);
        lv_obj_set_pos(grid, 0, 40);
        lv_obj_set_size(grid, kScreenW, lv_obj_get_height(root) - 40);
        lv_obj_set_style_pad_hor(grid, kGridPad, 0);
        lv_obj_set_style_pad_bottom(grid, 6, 0);
        lv_obj_set_style_pad_row(grid, kGap, 0);
        lv_obj_set_style_pad_column(grid, kGap, 0);
        lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
        makeScrollable(grid);

        const int n = m.config->deviceCount;
        const int halfW = (kScreenW - 2 * kGridPad - kGap) / 2;
        for (int i = 0; i < n; ++i) {
            // An odd last card spans the full width.
            const bool wide = (n % 2 == 1) && (i == n - 1);
            buildCard(grid, i, wide ? kScreenW - 2 * kGridPad : halfW);
        }
        for (int i = 0; i < n; ++i) update(i);
    }

    void onState(int i) override { update(i); }

    void tick(uint32_t) override {
        // Keep "Connecting..." / offline text fresh even without events.
    }

private:
    void buildEmpty(lv_obj_t* root) {
        lv_obj_t* col = box(root);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root) - 40);
        lv_obj_set_pos(col, 0, 36);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 6, 0);
        lv_obj_t* circle = iconCircle(col, 64, HD_ICON_HOUSE_WIFI, &hd_icons_32);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kLight), 0);
        lv_obj_set_style_margin_bottom(circle, 4, 0);
        label(col, "No devices yet", fTitle(), kText);
        lv_obj_t* hint = label(col, "Add lights and fans from your computer\nover USB, then they appear here.",
                               fCaption(), kText2);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    }

    void buildCard(lv_obj_t* grid, int i, int w) {
        const DeviceConfig& d = model().config->devices[i];
        DeviceCard& dc = cards_[i];
        dc.index = i;
        dc.card = surface(grid, w, kCardH, 14);
        lv_obj_add_flag(dc.card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(dc.card, onCardClicked, LV_EVENT_CLICKED, &dc);

        dc.iconBtn = box(dc.card);
        lv_obj_set_size(dc.iconBtn, 42, 42);
        lv_obj_align(dc.iconBtn, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_add_flag(dc.iconBtn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(dc.iconBtn, 8);
        lv_obj_set_style_radius(dc.iconBtn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dc.iconBtn, LV_OPA_COVER, 0);
        lv_obj_set_style_transform_scale(dc.iconBtn, 236, LV_STATE_PRESSED);
        lv_obj_set_style_transform_pivot_x(dc.iconBtn, 21, 0);
        lv_obj_set_style_transform_pivot_y(dc.iconBtn, 21, 0);
        lv_obj_add_event_cb(dc.iconBtn, onPowerClicked, LV_EVENT_CLICKED, &dc);
        dc.iconGlyph = icon(dc.iconBtn, glyphFor(d.type), &hd_icons_20, kText2);
        lv_obj_center(dc.iconGlyph);

        lv_obj_t* text = box(dc.card);
        lv_obj_set_size(text, w - 70, 40);
        lv_obj_align(text, LV_ALIGN_LEFT_MID, 62, 0);
        lv_obj_remove_flag(text, LV_OBJ_FLAG_CLICKABLE);
        dc.name = label(text, d.name, fBody(), kText);
        oneLine(dc.name, w - 72);
        lv_obj_align(dc.name, LV_ALIGN_TOP_LEFT, 0, 1);
        dc.status = label(text, "", fCaption(), kMuted);
        oneLine(dc.status, w - 72);
        lv_obj_align(dc.status, LV_ALIGN_BOTTOM_LEFT, 0, -1);
    }

    void update(int i) {
        if (i < 0 || i >= int(kMaxDevices) || !cards_[i].card) return;
        DeviceCard& dc = cards_[i];
        const UiModel& m = model();
        const DeviceState& s = m.states[i];
        const DeviceType type = m.config->devices[i].type;
        const bool usable = s.connection != ConnectionState::Offline && s.connection != ConnectionState::Error &&
                            s.connection != ConnectionState::AuthError;
        const bool on = s.known && s.power && usable;
        const uint32_t accent = accentFor(type);

        lv_obj_set_style_bg_color(dc.card, c(on ? tintFor(type) : kSurface), 0);
        lv_obj_set_style_bg_color(dc.iconBtn, c(on ? accent : kRaised), 0);
        lv_obj_set_style_text_color(dc.iconGlyph, c(on ? kBg : (usable ? kText2 : kMuted)), 0);
        lv_obj_set_style_text_color(dc.name, c(usable ? kText : kText2), 0);
        if (type == DeviceType::Light) lv_label_set_text(dc.iconGlyph, on ? HD_ICON_LIGHTBULB : HD_ICON_LIGHTBULB_OFF);

        char line[32];
        uint32_t color;
        statusLine(i, line, sizeof(line), color);
        lv_label_set_text(dc.status, line);
        lv_obj_set_style_text_color(dc.status, c(color), 0);

        const bool busy = s.pending > 0 || (s.connection == ConnectionState::Connecting && !s.known);
        if (busy && !dc.spinner) {
            dc.spinner = lv_spinner_create(dc.card);
            lv_spinner_set_anim_params(dc.spinner, 900, 240);
            lv_obj_set_size(dc.spinner, 50, 50);
            lv_obj_align(dc.spinner, LV_ALIGN_LEFT_MID, 6, 0);
            lv_obj_remove_flag(dc.spinner, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_arc_width(dc.spinner, 2, LV_PART_MAIN);
            lv_obj_set_style_arc_opa(dc.spinner, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_arc_width(dc.spinner, 2, LV_PART_INDICATOR);
            lv_obj_set_style_arc_color(dc.spinner, c(on ? accent : kText2), LV_PART_INDICATOR);
        } else if (!busy && dc.spinner) {
            lv_obj_delete(dc.spinner);
            dc.spinner = nullptr;
        }
    }

    static void onCardClicked(lv_event_t* e) {
        DeviceCard* dc = static_cast<DeviceCard*>(lv_event_get_user_data(e));
        const DeviceType t = model().config->devices[dc->index].type;
        haptic();
        navigate(t == DeviceType::Fan     ? PageId::Fan
                 : t == DeviceType::Light ? PageId::Light
                 : (t == DeviceType::Plug || t == DeviceType::Switch) ? PageId::Plug
                 : t == DeviceType::Remote                            ? PageId::Remote
                                                                      : PageId::DeviceInfo,
                 dc->index);
    }

    static void onPowerClicked(lv_event_t* e) {
        DeviceCard* dc = static_cast<DeviceCard*>(lv_event_get_user_data(e));
        const uint32_t now = millis();
        if (now - dc->lastTapMs < 450) return;  // ignore accidental double taps
        dc->lastTapMs = now;
        haptic();
        const DeviceState& s = model().states[dc->index];
        if (s.power && s.hasMeter && s.powerDw >= 50) {
            // A plug that is powering something: turning it off is one tap away
            // on its own page, with a confirmation. Never from a stray tap here.
            char w[16], msg[56];
            formatWatts(s.powerDw, w, sizeof(w));
            snprintf(msg, sizeof(msg), "Using %s - open it to turn off", w);
            toast(msg, false);
            return;
        }
        sendCommand(dc->index, CommandType::SetPower, s.power ? 0 : 1);
    }

    DeviceCard cards_[kMaxDevices];
};

}  // namespace

Page* createHomePage() { return new HomePage(); }

}  // namespace ui
}  // namespace hd
