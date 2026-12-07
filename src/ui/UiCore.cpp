// LVGL port for the Core2 (M5GFX display + FT6336 touch via M5Unified),
// screen navigation, status bar, navigation bar and toasts.
#include <Arduino.h>
#include <M5Unified.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstring>

#include "core/Log.h"
#include "hardware/Board.h"
#include "profiles/Profile.h"
#include "ui/Ui.h"
#include "ui/UiInternal.h"

#if HD_VOICE
#include "voice/VoiceService.h"
#endif

namespace hd {
namespace ui {

using namespace theme;

namespace {

#ifndef HD_DRAW_LINES
#define HD_DRAW_LINES 40  // rows per display draw buffer (two buffers, internal DMA RAM)
#endif
constexpr int kBufLines = HD_DRAW_LINES;

lv_display_t* gDisplay = nullptr;
lv_indev_t* gTouch = nullptr;
lv_obj_t* gStatusBar = nullptr;
lv_obj_t* gStatusTitle = nullptr;
lv_obj_t* gWifiIcon = nullptr;
#if HD_VOICE
lv_obj_t* gVoiceIcon = nullptr;  // hands-free is listening for the wake word
#endif
lv_obj_t* gBatteryIcon = nullptr;
lv_obj_t* gBatteryText = nullptr;
lv_obj_t* gNavBar = nullptr;
lv_obj_t* gNavTabs[3] = {};
lv_obj_t* gContent = nullptr;
lv_obj_t* gToast = nullptr;
lv_timer_t* gToastTimer = nullptr;

Page* gPage = nullptr;
PageId gPageId = PageId::Home;
int gPageArg = -1;
struct StackEntry {
    PageId id;
    int arg;
};
StackEntry gStack[8];
int gStackDepth = 0;
bool gSwallowing = false;
uint32_t gLastTick = 0;
uint32_t gLastStatus = 0;
int gInjectX = -1, gInjectY = -1;
int gInjectX2 = -1, gInjectY2 = -1;  // swipe end point (USB test tool)
uint32_t gInjectStart = 0, gInjectUntil = 0;

// ---------------------------------------------------------------- port

void flushCb(lv_display_t* disp, const lv_area_t* area, uint8_t* px) {
    const int32_t w = lv_area_get_width(area);
    const int32_t h = lv_area_get_height(area);
    // Wait for the previous DMA transfer before starting the next; LVGL then
    // renders into the other buffer while this one is transmitted.
    M5.Display.waitDMA();
    M5.Display.pushImageDMA(area->x1, area->y1, w, h, reinterpret_cast<const lgfx::swap565_t*>(px));
    lv_display_flush_ready(disp);
}

void touchCb(lv_indev_t*, lv_indev_data_t* data) {
    if (gInjectX >= 0) {
        if (int32_t(millis() - gInjectUntil) < 0) {
            data->point.x = gInjectX;
            data->point.y = gInjectY;
            if (gInjectX2 >= 0) {  // swipe: move linearly, then hold at the end point
                const uint32_t total = gInjectUntil - gInjectStart;
                const uint32_t moveMs = total > 120 ? total - 80 : total;
                uint32_t t = millis() - gInjectStart;
                if (t > moveMs) t = moveMs;
                data->point.x = gInjectX + int32_t(gInjectX2 - gInjectX) * int32_t(t) / int32_t(moveMs ? moveMs : 1);
                data->point.y = gInjectY + int32_t(gInjectY2 - gInjectY) * int32_t(t) / int32_t(moveMs ? moveMs : 1);
            }
            data->state = LV_INDEV_STATE_PRESSED;
            return;
        }
        gInjectX = -1;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    const auto& t = M5.Touch.getDetail();
    const bool pressed = M5.Touch.getCount() > 0 && t.isPressed() && t.y >= 0 && t.y < kScreenH;
    if (board().consumeWake() && pressed) gSwallowing = true;  // waking touch does nothing else
    if (gSwallowing || board().screenAsleep()) {
        if (!pressed) gSwallowing = false;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    if (pressed) {
        data->point.x = t.x;
        data->point.y = t.y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

uint32_t tickCb() { return millis(); }

// ---------------------------------------------------------------- chrome

void buildStatusBar(lv_obj_t* scr) {
    gStatusBar = box(scr);
    lv_obj_set_size(gStatusBar, kScreenW, kStatusH);
    lv_obj_align(gStatusBar, LV_ALIGN_TOP_MID, 0, 0);

    gStatusTitle = label(gStatusBar, "HOME DECK", fCaption(), kMuted);
    lv_obj_set_style_text_letter_space(gStatusTitle, 1, 0);
    lv_obj_align(gStatusTitle, LV_ALIGN_LEFT_MID, kPad, 1);

    gBatteryText = label(gStatusBar, "", fCaption(), kText2);
    lv_obj_align(gBatteryText, LV_ALIGN_RIGHT_MID, -kPad, 1);
    gBatteryIcon = icon(gStatusBar, HD_ICON_BATTERY_FULL, &hd_icons_16, kText2);
    lv_obj_align_to(gBatteryIcon, gBatteryText, LV_ALIGN_OUT_LEFT_MID, -4, 0);
    gWifiIcon = icon(gStatusBar, HD_ICON_WIFI_OFF, &hd_icons_16, kMuted);
    lv_obj_align_to(gWifiIcon, gBatteryIcon, LV_ALIGN_OUT_LEFT_MID, -8, 0);
#if HD_VOICE
    gVoiceIcon = icon(gStatusBar, HD_ICON_MIC, &hd_icons_16, kLight);
    lv_obj_add_flag(gVoiceIcon, LV_OBJ_FLAG_HIDDEN);
#endif
}

void updateStatusBar() {
    const UiModel& m = app().model();
    lv_label_set_text(gWifiIcon, m.wifiUp ? HD_ICON_WIFI : HD_ICON_WIFI_OFF);
    lv_obj_set_style_text_color(gWifiIcon, c(m.wifiUp ? kText2 : (m.wifiConfigured ? kError : kMuted)), 0);

    const int lvl = board().batteryLevel();
    const char* glyph = board().charging() ? HD_ICON_BATTERY_CHARGING
                        : lvl >= 70        ? HD_ICON_BATTERY_FULL
                        : lvl >= 35        ? HD_ICON_BATTERY_MEDIUM
                        : lvl >= 0         ? HD_ICON_BATTERY_LOW
                                           : HD_ICON_BATTERY;
    lv_label_set_text(gBatteryIcon, glyph);
    lv_obj_set_style_text_color(gBatteryIcon, c(lvl >= 0 && lvl < 15 && !board().charging() ? kError : kText2), 0);
    if (lvl >= 0) {
        lv_label_set_text_fmt(gBatteryText, "%d%%", lvl);
    } else {
        lv_label_set_text(gBatteryText, "");
    }
    lv_obj_align(gBatteryText, LV_ALIGN_RIGHT_MID, -kPad, 1);
    lv_obj_align_to(gBatteryIcon, gBatteryText, LV_ALIGN_OUT_LEFT_MID, lvl >= 0 ? -4 : 0, 0);
    lv_obj_align_to(gWifiIcon, gBatteryIcon, LV_ALIGN_OUT_LEFT_MID, -8, 0);
#if HD_VOICE
    lv_obj_set_flag(gVoiceIcon, LV_OBJ_FLAG_HIDDEN, !voice::service().listeningForWake());
    lv_obj_align_to(gVoiceIcon, gWifiIcon, LV_ALIGN_OUT_LEFT_MID, -8, 0);
#endif
}

const char* kTabGlyphs[3] = {HD_ICON_HOUSE, HD_ICON_LAYERS, HD_ICON_SETTINGS};
const char* kTabNames[3] = {"Home", "Scenes", "Settings"};
const PageId kTabPages[3] = {PageId::Home, PageId::Scenes, PageId::Settings};

void selectTab(int index) {
    for (int i = 0; i < 3; ++i) {
        const bool on = i == index;
        lv_obj_set_style_bg_opa(gNavTabs[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        for (uint32_t k = 0; k < lv_obj_get_child_count(gNavTabs[i]); ++k) {
            lv_obj_set_style_text_color(lv_obj_get_child(gNavTabs[i], k), c(on ? kText : kMuted), 0);
        }
    }
}

void goTab(int i) {
    gStackDepth = 0;
    replace(kTabPages[i]);
}

void buildNavBar(lv_obj_t* scr) {
    gNavBar = box(scr);
    lv_obj_set_size(gNavBar, kScreenW, kNavH);
    lv_obj_align(gNavBar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(gNavBar, c(kBg), 0);
    lv_obj_set_style_bg_opa(gNavBar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(gNavBar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(gNavBar, 1, 0);
    lv_obj_set_style_border_color(gNavBar, c(kSurface), 0);
    for (int i = 0; i < 3; ++i) {
        lv_obj_t* tab = box(gNavBar);
        gNavTabs[i] = tab;
        lv_obj_set_size(tab, 96, 30);
        lv_obj_align(tab, LV_ALIGN_LEFT_MID, 8 + i * 104, 0);  // aligned with the Core2 touch buttons
        lv_obj_add_flag(tab, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(tab, 5);
        lv_obj_set_style_radius(tab, 15, 0);
        lv_obj_set_style_bg_color(tab, c(kSurface), 0);
        lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(tab, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(tab, 6, 0);
        icon(tab, kTabGlyphs[i], &hd_icons_16, kMuted);
        label(tab, kTabNames[i], fCaption(), kMuted);
        lv_obj_add_event_cb(
            tab,
            [](lv_event_t* e) {
                haptic();
                goTab(int(intptr_t(lv_event_get_user_data(e))));
            },
            LV_EVENT_CLICKED, reinterpret_cast<void*>(intptr_t(i)));
    }
}

void layoutForPage() {
    const bool root = gPage->isRoot();
    const bool status = gPage->showsStatusBar();
    lv_obj_set_flag(gNavBar, LV_OBJ_FLAG_HIDDEN, !root);
    lv_obj_set_flag(gStatusBar, LV_OBJ_FLAG_HIDDEN, !status);
    const int top = status ? kStatusH : 0;
    const int h = kScreenH - top - (root ? kNavH : 0);
    lv_obj_set_pos(gContent, 0, top);
    lv_obj_set_size(gContent, kScreenW, h);
    selectTab(gPage->navIndex());
}

void show(PageId id, int arg) {
    if (gPage) {
        delete gPage;
        gPage = nullptr;
    }
    lv_obj_clean(gContent);
    lv_obj_scroll_to_y(gContent, 0, LV_ANIM_OFF);
    gPageId = id;
    gPageArg = arg;
    gPage = createPage(id, arg);
    layoutForPage();
    lv_obj_update_layout(gContent);  // pages size themselves from gContent's height
    gPage->build(gContent);
}

void hideToast(lv_timer_t*) {
    if (gToast) lv_obj_add_flag(gToast, LV_OBJ_FLAG_HIDDEN);
}

}  // namespace

// ---------------------------------------------------------------- public helpers

UiModel& model() { return app().model(); }

uint32_t accentFor(DeviceType t) {
    return t == DeviceType::Fan ? kFan : t == DeviceType::Light ? kLight : t == DeviceType::Remote ? kRemote : kSuccess;
}
uint32_t tintFor(DeviceType t) {
    return t == DeviceType::Fan ? kFanTint : t == DeviceType::Remote ? kRemoteTint : kLightTint;
}

const char* glyphFor(DeviceType t) {
    switch (t) {
        case DeviceType::Light: return HD_ICON_LIGHTBULB;
        case DeviceType::Fan: return HD_ICON_FAN;
        case DeviceType::Plug:
        case DeviceType::Switch: return HD_ICON_PLUG;
        case DeviceType::Remote: return HD_ICON_TV;
        default: return HD_ICON_ZAP;
    }
}

const char* connectionLabel(const DeviceState& s) {
    switch (s.connection) {
        case ConnectionState::Online: return "Online";
        case ConnectionState::Connecting: return "Connecting...";
        case ConnectionState::Discovering: return "Searching...";
        case ConnectionState::Offline: return "Offline";
        case ConnectionState::AuthError: return "Check local key";
        case ConnectionState::Error: return s.lastError[0] ? s.lastError : "Setup needed";
        default: return "Unknown";
    }
}

void statusLine(int i, char* out, size_t n, uint32_t& color) {
    const UiModel& m = model();
    const DeviceState& s = m.states[i];
    const DeviceConfig& d = m.config->devices[i];
    const uint32_t caps = m.caps[i];
    color = kMuted;
    if (d.driver == DriverType::IR) {
        snprintf(out, n, "%s", s.pending ? "Sending..." : "IR remote");
        color = kText2;
        return;
    }
    if (s.connection == ConnectionState::Error) {
        snprintf(out, n, "Setup needed");
        color = kWarning;
    } else if (s.connection == ConnectionState::AuthError) {
        snprintf(out, n, "Check key");
        color = kWarning;
    } else if (s.connection == ConnectionState::Offline) {
        snprintf(out, n, "Offline");
        color = kError;
    } else if (!s.known) {
        snprintf(out, n, "Connecting...");
    } else if (!s.power) {
        snprintf(out, n, "Off");
        color = kText2;
    } else {
        color = accentFor(d.type);
        if (d.type == DeviceType::Light && (caps & cap::Brightness)) {
            snprintf(out, n, "On \xE2\x80\xA2 %u%%", s.brightness);
        } else if (d.type == DeviceType::Fan && (caps & cap::FanSpeed) && s.fanSpeed) {
            snprintf(out, n, "Speed %u", s.fanSpeed);
        } else if ((caps & cap::PowerMeter) && s.hasMeter) {
            char w[16];
            formatWatts(s.powerDw, w, sizeof(w));
            snprintf(out, n, "On \xE2\x80\xA2 %s", w);
        } else {
            snprintf(out, n, "On");
        }
    }
}

uint32_t sendCommand(int index, CommandType t, int32_t value, uint16_t hue, uint8_t sat) {
    if (index < 0 || index >= model().config->deviceCount) return 0;
    DeviceCommand c;
    copyStr(c.deviceId, model().config->devices[index].id);
    c.type = t;
    c.value = value;
    c.hue = hue;
    c.saturation = sat;
    return app().sendCommand(c);
}

void haptic() { board().haptic(Haptic::Tap); }

void navigate(PageId id, int arg) {
    if (gPage && gStackDepth < int(sizeof(gStack) / sizeof(gStack[0]))) {
        gStack[gStackDepth++] = {gPageId, gPageArg};
    }
    show(id, arg);
}

void replace(PageId id, int arg) { show(id, arg); }

void back() {
    if (gStackDepth > 0) {
        StackEntry e = gStack[--gStackDepth];
        show(e.id, e.arg);
    } else {
        show(PageId::Home, -1);
    }
}

void toast(const char* text, bool ok) {
    if (!gToast) return;
    lv_obj_t* ic = lv_obj_get_child(gToast, 0);
    lv_obj_t* tx = lv_obj_get_child(gToast, 1);
    lv_label_set_text(ic, ok ? HD_ICON_CHECK : HD_ICON_CIRCLE_ALERT);
    lv_obj_set_style_text_color(ic, c(ok ? kSuccess : kError), 0);
    lv_label_set_text(tx, text);
    const bool navVisible = gPage && gPage->isRoot();
    lv_obj_align(gToast, LV_ALIGN_BOTTOM_MID, 0, navVisible ? -(kNavH + 6) : -8);
    lv_obj_remove_flag(gToast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(gToast);
    lv_timer_reset(gToastTimer);
    lv_timer_resume(gToastTimer);
}

void injectTap(int x, int y, uint32_t holdMs) {
    board().activity(millis());
    board().consumeWake();
    gInjectX = x;
    gInjectY = y;
    gInjectX2 = gInjectY2 = -1;
    gInjectStart = millis();
    gInjectUntil = gInjectStart + holdMs;
}

void injectSwipe(int x1, int y1, int x2, int y2, uint32_t durationMs) {
    injectTap(x1, y1, durationMs);
    gInjectX2 = x2;
    gInjectY2 = y2;
}

void dumpScreen() {
    // Rows of RGB888 as base64, framed for tools/provisioning/homedeck.py.
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static lgfx::rgb888_t line[kScreenW];
    static char out[kScreenW * 4 + 8];
    M5.Display.waitDMA();
    printf("@HDIMG begin %d %d\n", kScreenW, kScreenH);
    for (int y = 0; y < kScreenH; ++y) {
        M5.Display.readRect(0, y, kScreenW, 1, line);
        const uint8_t* src = reinterpret_cast<const uint8_t*>(line);
        const int n = kScreenW * 3;
        int w = 0;
        for (int i = 0; i < n; i += 3) {
            uint32_t v = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8) | src[i + 2];
            out[w++] = b64[(v >> 18) & 63];
            out[w++] = b64[(v >> 12) & 63];
            out[w++] = b64[(v >> 6) & 63];
            out[w++] = b64[v & 63];
        }
        out[w] = 0;
        printf("@HDIMG %d %s\n", y, out);
    }
    printf("@HDIMG end\n");
    fflush(stdout);
}

// ---------------------------------------------------------------- lifecycle

void begin() {
    lv_init();
    lv_tick_set_cb(tickCb);

    gDisplay = lv_display_create(kScreenW, kScreenH);
    lv_display_set_color_format(gDisplay, LV_COLOR_FORMAT_RGB565_SWAPPED);
    const size_t bufBytes = kScreenW * kBufLines * 2;
    void* buf1 = heap_caps_malloc(bufBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    void* buf2 = heap_caps_malloc(bufBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf1 || !buf2) HD_LOGE("Could not allocate display buffers");
    lv_display_set_buffers(gDisplay, buf1, buf2, bufBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(gDisplay, flushCb);
    M5.Display.startWrite();  // keep the SPI transaction open for DMA

    gTouch = lv_indev_create();
    lv_indev_set_type(gTouch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(gTouch, touchCb);

    theme::init(gDisplay);
    lv_obj_t* scr = lv_screen_active();
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    gContent = box(scr);
    buildStatusBar(scr);
    buildNavBar(scr);

    gToast = box(lv_layer_top());
    lv_obj_set_size(gToast, LV_SIZE_CONTENT, 34);
    lv_obj_set_style_max_width(gToast, 300, 0);
    lv_obj_set_style_radius(gToast, 17, 0);
    lv_obj_set_style_bg_color(gToast, c(kRaised), 0);
    lv_obj_set_style_bg_opa(gToast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(gToast, c(kBorder), 0);
    lv_obj_set_style_border_width(gToast, 1, 0);
    lv_obj_set_style_pad_hor(gToast, 14, 0);
    lv_obj_set_flex_flow(gToast, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(gToast, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(gToast, 8, 0);
    icon(gToast, HD_ICON_CHECK, &hd_icons_16, kSuccess);
    lv_obj_t* tx = label(gToast, "", fCaption(), kText);
    lv_label_set_long_mode(tx, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_width(tx, 250, 0);
    lv_obj_add_flag(gToast, LV_OBJ_FLAG_HIDDEN);
    gToastTimer = lv_timer_create(hideToast, 2800, nullptr);
    lv_timer_pause(gToastTimer);

    updateStatusBar();
    show(model().wifiConfigured ? PageId::Home : PageId::Setup, -1);
    HD_LOG("UI", "Dashboard ready");
}

void loop(uint32_t now) {
    if (!board().screenAsleep()) {
        // Core2 capacitive buttons under the screen mirror the navigation bar.
        const int b = M5.BtnA.wasClicked() ? 0 : M5.BtnB.wasClicked() ? 1 : M5.BtnC.wasClicked() ? 2 : -1;
        if (b >= 0) {
            haptic();
            if (gPage && gPage->onButton(b)) {
                // the page used it (e.g. B records a take on the Teach screen)
            } else if (b == 0) {
                gPage && gPage->isRoot() ? goTab(0) : back();
            } else {
                goTab(b);
            }
        }
    }
    if (now - gLastStatus > 1000) {
        gLastStatus = now;
        updateStatusBar();
    }
    if (now - gLastTick > 200) {
        gLastTick = now;
        if (gPage) gPage->tick(now);
    }
    lv_timer_handler();
}

void onEvent(const AppEvent& e) {
    switch (e.kind) {
        case EventKind::DeviceState: {
            const int i = model().indexOf(e.deviceId);
            if (i >= 0 && gPage) gPage->onState(i);
            return;
        }
        case EventKind::CommandResult:
            if (!e.ok && e.text[0]) toast(e.text, false);
            break;
        case EventKind::SceneResult:
            toast(e.text, e.ok);
            break;
        case EventKind::Wifi:
            updateStatusBar();
            break;
        default:
            break;
    }
    if (gPage) gPage->onEvent(e);
}

void onConfigChanged() {
    updateStatusBar();
    if (gPage && !gPage->rebuildOnConfigChange()) return;
    // Rebuild the current page; device pages fall back home if their device vanished.
    if ((gPageId == PageId::Light || gPageId == PageId::Fan || gPageId == PageId::DeviceInfo ||
         gPageId == PageId::Plug || gPageId == PageId::Remote) &&
        gPageArg >= model().config->deviceCount) {
        gStackDepth = 0;
        show(PageId::Home, -1);
    } else if (gPageId == PageId::Setup && model().wifiConfigured) {
        show(PageId::Home, -1);
    } else {
        show(gPageId, gPageArg);
    }
}

}  // namespace ui
}  // namespace hd
