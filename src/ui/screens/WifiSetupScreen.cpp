// On-device Wi-Fi onboarding: scan -> pick a network -> type the password on
// an on-screen keyboard -> connect, with clear success/failure feedback.
//
// The password is written straight to the Wi-Fi credential store and wiped
// from the text field afterwards; it is never logged or shown in full.
#include <Arduino.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/Log.h"
#include "hardware/Board.h"
#include "storage/Storage.h"
#include "ui/Ui.h"
#include "ui/components/MultiTapInput.h"
#include "ui/UiInternal.h"

namespace hd {
namespace ui {

using namespace theme;

namespace {

constexpr int kMaxNetworks = 16;
constexpr uint32_t kConnectTimeoutMs = 25000;

struct Network {
    char ssid[33];
    int8_t rssi;
    bool secured;
};

class WifiSetupPage : public Page {
public:
    bool isRoot() const override { return false; }

    ~WifiSetupPage() override {
        delete input_;
        memset(pending_, 0, sizeof(pending_));
    }

    void onEvent(const AppEvent& e) override {
        if (e.kind == EventKind::WifiTryResult && stage_ == Stage::Connecting) {
            if (e.ok) {
                toast("Wi-Fi connected", true);
                stage_ = Stage::Done;
                lv_async_call([](void*) { replace(PageId::Home); }, nullptr);
            } else {
                showFailure(e.text);
            }
            return;
        }
        if (e.kind != EventKind::WifiScanDone || !scanning_) return;
        scanning_ = false;
        collect();
        if (stage_ == Stage::List) showList();
    }

    void build(lv_obj_t* root) override {
        root_ = root;
        showList();
        startScan();
    }

    void tick(uint32_t now) override {
        if (stage_ == Stage::List && scanning_ && now - scanStarted_ > 15000) {
            scanning_ = false;  // no answer from the network task
            count_ = 0;
            showList();
        }
        if (stage_ == Stage::Connecting && now - connectStarted_ > kConnectTimeoutMs + 5000) {
            showFailure("No response from the network");
        }
    }

private:
    enum class Stage { List, Password, Connecting, Failed, Done };

    // ------------------------------------------------------------ scanning

    void startScan() {
        app().requestWifiScan();
        scanning_ = true;
        scanStarted_ = millis();
    }

    void collect() {
        int n = 0;
        const ScannedNetwork* res = app().scanResults(n);
        count_ = 0;
        for (int i = 0; i < n && count_ < kMaxNetworks; ++i, ++count_) {
            copyStr(nets_[count_].ssid, res[i].ssid);
            nets_[count_].rssi = res[i].rssi;
            nets_[count_].secured = res[i].secured;
        }
    }

    // ------------------------------------------------------------ stages

    lv_obj_t* header(const char* title, bool withRefresh) {
        lv_obj_clean(root_);
        lv_obj_t* bar = box(root_);
        lv_obj_set_size(bar, kScreenW, 44);
        lv_obj_t* b = backButton(bar);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        lv_obj_t* t = label(bar, title, fTitle(), kText);
        oneLine(t, 200);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 48, 0);
        if (withRefresh) {
            lv_obj_t* r = box(bar);
            lv_obj_set_size(r, 40, 40);
            lv_obj_align(r, LV_ALIGN_RIGHT_MID, -6, 0);
            lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(r, c(kSurface), LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
            lv_obj_t* ic = icon(r, HD_ICON_REFRESH_CW, &hd_icons_20, kText2);
            lv_obj_center(ic);
            lv_obj_add_event_cb(r, onRefresh, LV_EVENT_CLICKED, this);
        }
        return bar;
    }

    void showList() {
        stage_ = Stage::List;
        header("Choose Wi-Fi", !scanning_);
        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 0, 44);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_) - 44);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 6, 0);
        lv_obj_set_style_pad_bottom(col, 8, 0);
        makeScrollable(col);

        if (scanning_) {
            lv_obj_t* sp = lv_spinner_create(col);
            lv_obj_set_size(sp, 36, 36);
            lv_obj_set_style_margin_top(sp, 30, 0);
            lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
            lv_obj_set_style_arc_color(sp, c(kRaised), LV_PART_MAIN);
            lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
            lv_obj_set_style_arc_color(sp, c(kLight), LV_PART_INDICATOR);
            label(col, "Looking for networks...", fCaption(), kText2);
            return;
        }
        if (count_ == 0) {
            label(col, "No networks found. Home Deck needs a\n2.4 GHz network. Tap refresh to retry.", fCaption(),
                  kText2);
        }
        for (int i = 0; i < count_; ++i) {
            lv_obj_t* row = surface(col, 296, 42, 12);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            const int8_t r = nets_[i].rssi;
            const char* g = r > -60 ? HD_ICON_WIFI : (r > -72 ? HD_ICON_WIFI_HIGH : (r > -82 ? HD_ICON_WIFI_LOW : HD_ICON_WIFI_ZERO));
            lv_obj_t* ic = icon(row, g, &hd_icons_20, r > -72 ? kSuccess : kWarning);
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
            lv_obj_t* name = label(row, nets_[i].ssid, fBody(), kText);
            oneLine(name, 200);
            lv_obj_align(name, LV_ALIGN_LEFT_MID, 44, 0);
            if (nets_[i].secured) {
                lv_obj_t* lock = icon(row, HD_ICON_LOCK, &hd_icons_16, kMuted);
                lv_obj_align(lock, LV_ALIGN_RIGHT_MID, -12, 0);
            }
            lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(row, onNetwork, LV_EVENT_CLICKED, this);
        }
    }

    void showPassword() {
        stage_ = Stage::Password;
        dropInput();
        lv_obj_clean(root_);
        lv_obj_t* b = backButton(root_);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        char ph[48];
        snprintf(ph, sizeof(ph), "Password for %s", selected_.ssid);
        MultiTapInput::Options o;
        o.placeholder = ph;
        o.action = "Join";
        o.secret = true;
        o.minLength = 8;  // WPA2/WPA3 minimum
        o.maxLength = 63;
        input_ = new MultiTapInput();
        input_->create(root_, 0, 48, o, onJoin, this);
    }

    void dropInput() {
        delete input_;  // wipes the typed text; widgets go with lv_obj_clean
        input_ = nullptr;
    }

    static void onJoin(void* ctx) {
        auto* p = static_cast<WifiSetupPage*>(ctx);
        copyStr(p->pending_, p->input_->text());
        // Rebuild outside the key's own event handler.
        lv_async_call([](void* u) {
            auto* pg = static_cast<WifiSetupPage*>(u);
            pg->connect(pg->pending_);
            memset(pg->pending_, 0, sizeof(pg->pending_));
        }, p);
    }

    void connect(const char* password) {
        app().tryWifi(selected_.ssid, password);  // saved only if it works
        dropInput();  // do not keep the password in the UI
        stage_ = Stage::Connecting;
        connectStarted_ = millis();
        header("Connecting", false);
        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 0, 44);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_) - 44);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 10, 0);
        lv_obj_t* sp = lv_spinner_create(col);
        lv_obj_set_size(sp, 44, 44);
        lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_color(sp, c(kRaised), LV_PART_MAIN);
        lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(sp, c(kLight), LV_PART_INDICATOR);
        char msg[64];
        snprintf(msg, sizeof(msg), "Joining %s...", selected_.ssid);
        label(col, msg, fBody(), kText);
    }

    void showFailure(const char* reason) {
        stage_ = Stage::Failed;
        const bool wrongPw = strstr(reason, "password") != nullptr;
        header(wrongPw ? "Incorrect password" : "Couldn't connect", false);
        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 0, 44);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_) - 44);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 8, 0);
        lv_obj_t* circle = iconCircle(col, 52, wrongPw ? HD_ICON_LOCK : HD_ICON_WIFI_OFF, &hd_icons_24);
        lv_obj_set_style_bg_color(circle, c(0x3A2326), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kError), 0);
        char msg[112];
        if (wrongPw) {
            snprintf(msg, sizeof(msg), "%s rejected the password.\nNothing was saved - try again.", selected_.ssid);
        } else {
            snprintf(msg, sizeof(msg), "%s: %s.\nHome Deck needs a 2.4 GHz network.", selected_.ssid, reason);
        }
        lv_obj_t* l = label(col, msg, fCaption(), kText2);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* row = box(col);
        lv_obj_set_size(row, 300, 36);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_t* retry = pill(row, HD_ICON_LOCK, "Try again", 128, 34);
        lv_obj_set_style_bg_color(retry, c(kLight), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(retry, 0), c(kBg), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(retry, 1), c(kBg), 0);
        lv_obj_add_event_cb(retry, [](lv_event_t* e) {
            auto* p = static_cast<WifiSetupPage*>(lv_event_get_user_data(e));
            haptic();
            lv_async_call([](void* u) { static_cast<WifiSetupPage*>(u)->showPassword(); }, p);
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* other = pill(row, HD_ICON_WIFI, "Other network", 140, 34);
        lv_obj_add_event_cb(other, [](lv_event_t* e) {
            auto* p = static_cast<WifiSetupPage*>(lv_event_get_user_data(e));
            haptic();
            lv_async_call([](void* u) {
                auto* pg = static_cast<WifiSetupPage*>(u);
                pg->startScan();
                pg->showList();
            }, p);
        }, LV_EVENT_CLICKED, this);
        board().haptic(Haptic::Error);
    }

    // ------------------------------------------------------------ events

    static void onBack(lv_event_t* e) {
        auto* p = static_cast<WifiSetupPage*>(lv_event_get_user_data(e));
        haptic();
        if (p->stage_ == Stage::Password || p->stage_ == Stage::Failed) {
            p->dropInput();
            lv_async_call([](void* u) { static_cast<WifiSetupPage*>(u)->showList(); }, p);
        } else {
            back();
        }
    }

    static void onRefresh(lv_event_t* e) {
        auto* p = static_cast<WifiSetupPage*>(lv_event_get_user_data(e));
        haptic();
        p->startScan();
        p->showList();
    }

    static void onNetwork(lv_event_t* e) {
        auto* p = static_cast<WifiSetupPage*>(lv_event_get_user_data(e));
        haptic();
        const int i = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        p->selected_ = p->nets_[i];
        if (p->selected_.secured) {
            p->showPassword();
        } else {
            p->connect("");
        }
    }

    lv_obj_t* root_ = nullptr;
    MultiTapInput* input_ = nullptr;
    Stage stage_ = Stage::List;
    bool scanning_ = false;
    uint32_t scanStarted_ = 0;
    uint32_t connectStarted_ = 0;
    Network nets_[kMaxNetworks] = {};
    int count_ = 0;
    Network selected_ = {};
    char pending_[64] = {};
};

}  // namespace

Page* createWifiSetupPage() { return new WifiSetupPage(); }

}  // namespace ui
}  // namespace hd
