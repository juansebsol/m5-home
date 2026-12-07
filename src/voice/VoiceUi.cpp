// LVGL port for the Core2 (M5GFX display + touch via M5Unified), status bar,
// tab bar, page navigation and toasts. Modelled on Home Deck's ui/UiCore.cpp;
// kept separate because Home Deck's chrome is tied to its own pages and tabs.
#include "voice/VoiceUi.h"

#include <Arduino.h>
#include <M5Unified.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstring>

#include "core/Log.h"
#include "hardware/Board.h"

namespace hd {
namespace voice {
namespace vui {

using namespace ui::theme;

#ifndef HD_VOICE_DRAW_LINES
#define HD_VOICE_DRAW_LINES 40  // rows per display draw buffer (two buffers, internal DMA RAM)
#endif

namespace {

lv_display_t* gDisplay = nullptr;
lv_indev_t* gTouch = nullptr;
lv_obj_t* gStatusBar = nullptr;
lv_obj_t* gWifiIcon = nullptr;
lv_obj_t* gBatteryIcon = nullptr;
lv_obj_t* gBatteryText = nullptr;
lv_obj_t* gNavBar = nullptr;
lv_obj_t* gNavTabs[3] = {};
lv_obj_t* gContent = nullptr;
lv_obj_t* gToast = nullptr;
lv_timer_t* gToastTimer = nullptr;

Page* gPage = nullptr;
PageId gPageId = PageId::Listen;
int gPageArg = -1;
struct StackEntry {
    PageId id;
    int arg;
};
StackEntry gStack[6];
int gStackDepth = 0;
bool gSwallowing = false;
uint32_t gLastTick = 0;
uint32_t gLastStatus = 0;
int gInjectX = -1, gInjectY = -1;
uint32_t gInjectUntil = 0;
int gPendingButton = -1;

void flushCb(lv_display_t* disp, const lv_area_t* area, uint8_t* px) {
    const int32_t w = lv_area_get_width(area);
    const int32_t h = lv_area_get_height(area);
    M5.Display.waitDMA();
    M5.Display.pushImageDMA(area->x1, area->y1, w, h, reinterpret_cast<const lgfx::swap565_t*>(px));
    lv_display_flush_ready(disp);
}

void touchCb(lv_indev_t*, lv_indev_data_t* data) {
    if (gInjectX >= 0) {
        if (int32_t(millis() - gInjectUntil) < 0) {
            data->point.x = gInjectX;
            data->point.y = gInjectY;
            data->state = LV_INDEV_STATE_PRESSED;
            return;
        }
        gInjectX = -1;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    const auto& t = M5.Touch.getDetail();
    const bool pressed = M5.Touch.getCount() > 0 && t.isPressed() && t.y >= 0 && t.y < kScreenH;
    if (board().consumeWake() && pressed) gSwallowing = true;  // the waking touch does nothing else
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

void buildStatusBar(lv_obj_t* scr) {
    gStatusBar = box(scr);
    lv_obj_set_size(gStatusBar, kScreenW, kStatusH);
    lv_obj_align(gStatusBar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t* title = label(gStatusBar, "HOME DECK VOICE", fCaption(), kMuted);
    lv_obj_set_style_text_letter_space(title, 1, 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, kPad, 1);
    gBatteryText = label(gStatusBar, "", fCaption(), kText2);
    lv_obj_align(gBatteryText, LV_ALIGN_RIGHT_MID, -kPad, 1);
    gBatteryIcon = icon(gStatusBar, HD_ICON_BATTERY_FULL, &hd_icons_16, kText2);
    lv_obj_align_to(gBatteryIcon, gBatteryText, LV_ALIGN_OUT_LEFT_MID, -4, 0);
    gWifiIcon = icon(gStatusBar, HD_ICON_WIFI_OFF, &hd_icons_16, kMuted);
    lv_obj_align_to(gWifiIcon, gBatteryIcon, LV_ALIGN_OUT_LEFT_MID, -8, 0);
}

void updateStatusBar() {
    const VoiceModel& m = app().model();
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
}

const char* kTabGlyphs[3] = {HD_ICON_MIC, HD_ICON_PLUS, HD_ICON_AUDIO_LINES};
const char* kTabNames[3] = {"Listen", "Teach", "Words"};

void selectTab(int index) {
    for (int i = 0; i < 3; ++i) {
        const bool on = i == index;
        lv_obj_set_style_bg_opa(gNavTabs[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        for (uint32_t k = 0; k < lv_obj_get_child_count(gNavTabs[i]); ++k) {
            lv_obj_set_style_text_color(lv_obj_get_child(gNavTabs[i], k), c(on ? kText : kMuted), 0);
        }
    }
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
        lv_obj_align(tab, LV_ALIGN_LEFT_MID, 8 + i * 104, 0);  // over the Core2 touch buttons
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

void show(PageId id, int arg) {
    if (gPage) {
        delete gPage;  // before the widgets go: pages free their keypads first
        gPage = nullptr;
    }
    lv_obj_clean(gContent);
    lv_obj_scroll_to_y(gContent, 0, LV_ANIM_OFF);
    gPageId = id;
    gPageArg = arg;
    gPage = createPage(id, arg);
    const bool root = gPage->isRoot();
    lv_obj_set_flag(gNavBar, LV_OBJ_FLAG_HIDDEN, !root);
    lv_obj_set_pos(gContent, 0, kStatusH);
    lv_obj_set_size(gContent, kScreenW, kScreenH - kStatusH - (root ? kNavH : 0));
    selectTab(gPage->navIndex());
    lv_obj_update_layout(gContent);
    gPage->build(gContent);
}

void hideToast(lv_timer_t*) {
    if (gToast) lv_obj_add_flag(gToast, LV_OBJ_FLAG_HIDDEN);
}

void handleButton(int b) {
    if (gPage && gPage->onButton(b)) return;
    if (b == 0) {
        gPage && gPage->isRoot() ? goTab(0) : back();
    } else {
        goTab(b);
    }
}

}  // namespace

// ---------------------------------------------------------------- helpers

uint32_t accentFor(DeviceType t) {
    return t == DeviceType::Fan ? kFan : t == DeviceType::Light ? kLight : kSuccess;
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

void deviceStatus(int i, char* out, size_t n, uint32_t& color) {
    const VoiceModel& m = app().model();
    const DeviceState& s = m.states[i];
    color = kMuted;
    switch (s.connection) {
        case ConnectionState::Error:
            snprintf(out, n, "%s", s.lastError[0] ? s.lastError : "Setup needed");
            color = kWarning;
            return;
        case ConnectionState::AuthError:
            snprintf(out, n, "Check local key");
            color = kWarning;
            return;
        case ConnectionState::Offline:
            snprintf(out, n, "Offline");
            color = kError;
            return;
        default:
            break;
    }
    if (!s.known) {
        snprintf(out, n, "Connecting...");
    } else {
        snprintf(out, n, "%s", s.power ? "On" : "Off");
        color = s.power ? accentFor(m.config->devices[i].type) : kText2;
    }
}

lv_obj_t* header(lv_obj_t* root, const char* title, lv_event_cb_t onBack, void* ctx) {
    lv_obj_t* bar = box(root);
    lv_obj_set_size(bar, kScreenW, 44);
    int x = kPad;
    if (onBack) {
        lv_obj_t* b = backButton(bar);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, ctx);
        x = 48;
    }
    lv_obj_t* t = label(bar, title, fTitle(), kText);
    oneLine(t, kScreenW - x - 8);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, x, 0);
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

void haptic() { board().haptic(Haptic::Tap); }

void navigate(PageId id, int arg) {
    if (gPage && gStackDepth < int(sizeof(gStack) / sizeof(gStack[0]))) gStack[gStackDepth++] = {gPageId, gPageArg};
    show(id, arg);
}

void replace(PageId id, int arg) { show(id, arg); }

void back() {
    if (gStackDepth > 0) {
        const StackEntry e = gStack[--gStackDepth];
        show(e.id, e.arg);
    } else {
        show(PageId::Listen, -1);
    }
}

void goTab(int i) {
    if (i == 1) {  // Teach is a flow (no tab bar); back returns to where it was opened
        if (gPageId != PageId::Teach) navigate(PageId::Teach, -1);
        return;
    }
    gStackDepth = 0;
    replace(i == 0 ? PageId::Listen : PageId::Words);
}

PageId current() { return gPageId; }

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
    gInjectUntil = millis() + holdMs;
}

void pressButton(int b) {
    board().activity(millis());
    gPendingButton = b;
}

void dumpScreen() {
    // Rows of RGB888 as base64 (Home Deck's format).
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static lgfx::rgb888_t line[kScreenW];
    static char out[kScreenW * 4 + 8];
    M5.Display.waitDMA();
    printf("@HDIMG begin %d %d\n", kScreenW, kScreenH);
    for (int y = 0; y < kScreenH; ++y) {
        M5.Display.readRect(0, y, kScreenW, 1, line);
        const uint8_t* src = reinterpret_cast<const uint8_t*>(line);
        int w = 0;
        for (int i = 0; i < kScreenW * 3; i += 3) {
            const uint32_t v = (uint32_t(src[i]) << 16) | (uint32_t(src[i + 1]) << 8) | src[i + 2];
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
    // Two DMA buffers in internal RAM; smaller if the encoder scratch left less room.
    void* buf1 = nullptr;
    void* buf2 = nullptr;
    size_t bufBytes = 0;
    for (int lines : {HD_VOICE_DRAW_LINES, 20, 10}) {
        bufBytes = size_t(kScreenW) * lines * 2;
        buf1 = heap_caps_malloc(bufBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        buf2 = heap_caps_malloc(bufBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (buf1 && buf2) {
            HD_LOG("UI", "Display buffers: 2 x %u bytes (%d lines)", unsigned(bufBytes), lines);
            break;
        }
        free(buf1);
        free(buf2);
        buf1 = buf2 = nullptr;
    }
    if (!buf1) HD_LOGE("Could not allocate display buffers");
    lv_display_set_buffers(gDisplay, buf1, buf2, bufBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(gDisplay, flushCb);
    M5.Display.startWrite();

    gTouch = lv_indev_create();
    lv_indev_set_type(gTouch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(gTouch, touchCb);

    ui::theme::init(gDisplay);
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
    show(PageId::Listen, -1);
    HD_LOG("UI", "Voice screens ready");
}

void loop(uint32_t now) {
    if (!board().screenAsleep()) {
        int b = -1;
        if (M5.BtnA.wasClicked()) b = 0;
        else if (M5.BtnB.wasClicked()) b = 1;
        else if (M5.BtnC.wasClicked()) b = 2;
        if (b < 0 && gPendingButton >= 0) b = gPendingButton;
        gPendingButton = -1;
        if (b >= 0) {
            haptic();
            handleButton(b);
        }
    }
    if (now - gLastStatus > 1000) {
        gLastStatus = now;
        updateStatusBar();
    }
    if (now - gLastTick >= 40) {
        gLastTick = now;
        if (gPage) gPage->tick(now);
    }
    lv_timer_handler();
}

void onEvent(const AppEvent& e) {
    if (e.kind == EventKind::Wifi) updateStatusBar();
    if (e.kind == EventKind::DeviceState && gPage) {
        const int i = app().model().indexOf(e.deviceId);
        if (i >= 0) gPage->onState(i);
    }
}

void onVoice(const VoiceEvent& e) {
    if (gPage) gPage->onVoice(e);
}

void onListenChanged() {
    if (gPage) gPage->onListenChanged();
}

}  // namespace vui
}  // namespace voice
}  // namespace hd
