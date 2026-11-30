// Add Shelly devices: Settings -> Devices -> Add device -> Shelly devices.
//
//   scan (mDNS, a few seconds) -> list with live state and watts ->
//   device page where it can be switched to see which plug it is ->
//   name (pre-filled with the name stored on the device) -> added.
//
// Shelly devices need no account, key or cloud: everything here is local HTTP.
#include <Arduino.h>

#include <cstdio>
#include <cstring>

#include "hardware/Board.h"
#include "storage/Storage.h"
#include "ui/Ui.h"
#include "ui/UiInternal.h"
#include "ui/components/MultiTapInput.h"

namespace hd {
namespace ui {

using namespace theme;

namespace {

constexpr uint32_t kTestTimeoutMs = 8000;

class AddShellyPage : public Page {
public:
    bool isRoot() const override { return false; }
    bool rebuildOnConfigChange() const override { return false; }
    ~AddShellyPage() override { delete input_; }

    void build(lv_obj_t* root) override {
        root_ = root;
        startScan();
    }

    void tick(uint32_t now) override {
        if (testing_ && now - testStarted_ > kTestTimeoutMs) {
            testing_ = false;
            toast("No answer from the device", false);
            if (stage_ == Stage::Detail) showDetail();
        }
    }

    void onEvent(const AppEvent& e) override {
        if (e.kind == EventKind::ShellyScanDone && stage_ == Stage::Scan) {
            loadFound();
            if (e.value < 0) {
                showMessage(HD_ICON_WIFI_OFF, "Not connected", "Connect Home Deck to Wi-Fi first.");
            } else {
                showList();
            }
        } else if (e.kind == EventKind::ShellyTestDone && testing_ && int(e.index) == appIndex_[sel_]) {
            testing_ = false;
            int n = 0;
            const ShellyFound* f = app().shellyFound(n);
            if (e.index < n && !strcmp(f[e.index].id, found_[sel_].f.id)) found_[sel_].f = f[e.index];
            if (!e.ok) {
                board().haptic(Haptic::Error);
                toast(e.text, false);
            }
            if (stage_ == Stage::Detail) showDetail();
        }
    }

private:
    enum class Stage { Scan, List, Detail, Name, Done };

    struct Entry {
        ShellyFound f;
        bool added;
    };

    // ------------------------------------------------------------ helpers

    void clearRoot() {
        delete input_;
        input_ = nullptr;
        lv_obj_clean(root_);
        confirm_ = nullptr;
    }

    lv_obj_t* header(const char* title) {
        clearRoot();
        lv_obj_t* bar = box(root_);
        lv_obj_set_size(bar, kScreenW, 44);
        lv_obj_t* b = backButton(bar);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        lv_obj_t* t = label(bar, title, fTitle(), kText);
        oneLine(t, 250);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 48, 0);
        return bar;
    }

    lv_obj_t* column(int top) {
        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 0, top);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_) - top);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 8, 0);
        return col;
    }

    lv_obj_t* primaryPill(lv_obj_t* parent, const char* glyph, const char* text, int w) {
        lv_obj_t* p = pill(parent, glyph, text, w, 36);
        lv_obj_set_style_bg_color(p, c(kSuccess), 0);
        for (uint32_t i = 0; i < lv_obj_get_child_count(p); ++i) {
            lv_obj_set_style_text_color(lv_obj_get_child(p, i), c(kBg), 0);
        }
        return p;
    }

    static const char* displayName(const ShellyFound& f) {
        if (f.name[0]) return f.name;
        return f.type == DeviceType::Plug ? "Unnamed plug" : "Unnamed switch";
    }

    // "Shelly Plug US • On • 12 W"
    static void summary(const ShellyFound& f, char* out, size_t n) {
        if (f.authEnabled) {
            snprintf(out, n, "%s \xE2\x80\xA2 password set", f.model);
        } else if (!f.statusOk) {
            snprintf(out, n, "%s", f.model);
        } else if (f.output && f.hasMeter) {
            char w[16];
            formatWatts(f.powerDw, w, sizeof(w));
            snprintf(out, n, "%s \xE2\x80\xA2 On \xE2\x80\xA2 %s", f.model, w);
        } else {
            snprintf(out, n, "%s \xE2\x80\xA2 %s", f.model, f.output ? "On" : "Off");
        }
    }

    void loadFound() {
        int n = 0;
        const ShellyFound* f = app().shellyFound(n);
        count_ = 0;
        for (int pass = 0; pass < 2; ++pass) {  // not-yet-added first
            for (int i = 0; i < n && count_ < kMaxShelly; ++i) {
                const bool added = model().indexOf(f[i].id) >= 0;
                if (added != (pass == 1)) continue;
                found_[count_].f = f[i];
                found_[count_].added = added;
                ++count_;
            }
        }
        // Tests address the network task's list by index: keep a map back to it.
        for (int k = 0; k < count_; ++k) {
            appIndex_[k] = -1;
            for (int i = 0; i < n; ++i) {
                if (!strcmp(f[i].id, found_[k].f.id)) appIndex_[k] = i;
            }
        }
    }

    // ------------------------------------------------------------ scan

    void startScan() {
        stage_ = Stage::Scan;
        header("Shelly devices");
        lv_obj_t* col = column(44);
        lv_obj_t* sp = lv_spinner_create(col);
        lv_obj_set_size(sp, 46, 46);
        lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_color(sp, c(kRaised), LV_PART_MAIN);
        lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(sp, c(kSuccess), LV_PART_INDICATOR);
        label(col, "Looking for Shelly devices...", fBody(), kText);
        label(col, "This takes a few seconds", fCaption(), kMuted);
        app().requestShellyScan();
    }

    void showMessage(const char* glyph, const char* title, const char* text) {
        stage_ = Stage::List;
        header("Shelly devices");
        lv_obj_t* col = column(44);
        lv_obj_t* circle = iconCircle(col, 52, glyph, &hd_icons_24);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kText2), 0);
        label(col, title, fTitle(), kText);
        lv_obj_t* l = label(col, text, fCaption(), kText2);
        lv_obj_set_width(l, 270);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* again = pill(col, HD_ICON_REFRESH_CW, "Search again", 150, 36);
        lv_obj_add_event_cb(again, onRescan, LV_EVENT_CLICKED, this);
    }

    // ------------------------------------------------------------ list

    void showList() {
        stage_ = Stage::List;
        if (count_ == 0) {
            showMessage(HD_ICON_PLUG, "No Shelly devices found",
                        "Set them up in the Shelly app first, on the same Wi-Fi as Home Deck.");
            return;
        }
        header("Shelly devices");
        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 0, 44);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_) - 44);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 6, 0);
        lv_obj_set_style_pad_bottom(col, 8, 0);
        makeScrollable(col);

        for (int i = 0; i < count_; ++i) {
            const ShellyFound& f = found_[i].f;
            const bool added = found_[i].added;
            lv_obj_t* row = surface(col, 296, 54, 12);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            const bool on = f.statusOk && f.output;
            lv_obj_t* ic = iconCircle(row, 36, f.authEnabled ? HD_ICON_LOCK : (f.type == DeviceType::Plug ? HD_ICON_PLUG : HD_ICON_ZAP),
                                      &hd_icons_20);
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 9, 0);
            lv_obj_set_style_bg_color(ic, c(on ? kSuccess : kRaised), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(ic, 0), c(on ? kBg : kText2), 0);
            lv_obj_t* title = label(row, displayName(f), fBody(), added ? kText2 : (f.name[0] ? kText : kText2));
            oneLine(title, added ? 150 : 200);
            lv_obj_align(title, LV_ALIGN_TOP_LEFT, 54, 8);
            char sub[64];
            summary(f, sub, sizeof(sub));
            lv_obj_t* st = label(row, sub, fCaption(), on ? kSuccess : kMuted);
            oneLine(st, 210);
            lv_obj_align(st, LV_ALIGN_BOTTOM_LEFT, 54, -8);
            if (added) {
                lv_obj_t* tag = label(row, "Added", fCaption(), kSuccess);
                lv_obj_align(tag, LV_ALIGN_TOP_RIGHT, -12, 9);
            } else {
                lv_obj_t* ch = icon(row, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
                lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -10, 0);
            }
            lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(row, onPick, LV_EVENT_CLICKED, this);
        }
        lv_obj_t* again = pill(col, HD_ICON_REFRESH_CW, "Search again", 150, 34);
        lv_obj_set_style_margin_top(again, 4, 0);
        lv_obj_add_event_cb(again, onRescan, LV_EVENT_CLICKED, this);
    }

    static void onPick(lv_event_t* e) {
        auto* p = static_cast<AddShellyPage*>(lv_event_get_user_data(e));
        haptic();
        p->sel_ = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        lv_async_call([](void* u) { static_cast<AddShellyPage*>(u)->showDetail(); }, p);
    }

    static void onRescan(lv_event_t* e) {
        haptic();
        lv_async_call([](void* u) { static_cast<AddShellyPage*>(u)->startScan(); }, lv_event_get_user_data(e));
    }

    // ------------------------------------------------------------ detail + test

    void showDetail() {
        stage_ = Stage::Detail;
        const Entry& en = found_[sel_];
        const ShellyFound& f = en.f;
        header(displayName(f));
        const bool on = f.statusOk && f.output;

        // Hero: switchable circle + live state.
        lv_obj_t* circle = iconCircle(root_, 64, HD_ICON_POWER, &hd_icons_32);
        lv_obj_set_pos(circle, 20, 52);
        lv_obj_set_style_bg_color(circle, c(on ? kSuccess : kRaised), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(on ? kBg : kText2), 0);
        lv_obj_t* st = label(root_, testing_ ? "Switching..." : (!f.statusOk ? "Unknown" : (on ? "On" : "Off")),
                             fHeading(), on ? kSuccess : kText);
        lv_obj_set_pos(st, 100, 54);
        char line[64];
        if (f.statusOk && f.hasMeter) {
            char w[16];
            formatWatts(f.powerDw, w, sizeof(w));
            snprintf(line, sizeof(line), "Using %s", w);
            lv_obj_t* wl = label(root_, line, fBody(), kText2);
            lv_obj_set_pos(wl, 100, 80);
        }
        snprintf(line, sizeof(line), "%s \xE2\x80\xA2 %s", f.model, f.ip);
        lv_obj_t* meta = label(root_, line, fCaption(), kMuted);
        oneLine(meta, 210);
        lv_obj_set_pos(meta, 100, 100);

        if (f.authEnabled) {
            lv_obj_t* note = label(root_, "This device has a password set.\nHome Deck can't use Shelly passwords yet.",
                                   fCaption(), kWarning);
            lv_obj_set_pos(note, 20, 132);
            return;
        }

        // Test: switch it and watch which plug clicks.
        lv_obj_t* test = pill(root_, HD_ICON_POWER, testing_ ? "..." : (on ? "Turn off" : "Turn on"), 130, 38);
        lv_obj_set_pos(test, 20, 128);
        if (!testing_) {
            lv_obj_add_event_cb(test, onTest, LV_EVENT_CLICKED, this);
            lv_obj_add_flag(circle, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(circle, onTest, LV_EVENT_CLICKED, this);
        }
        lv_obj_t* hint = label(root_, "Switch it to see\nwhich one it is", fCaption(), kMuted);
        lv_obj_set_pos(hint, 162, 131);

        if (en.added) {
            lv_obj_t* tag = label(root_, "Already added", fCaption(), kSuccess);
            lv_obj_align(tag, LV_ALIGN_BOTTOM_RIGHT, -kPad, -16);
        } else {
            lv_obj_t* next = primaryPill(root_, nullptr, "Next", 110);
            lv_obj_align(next, LV_ALIGN_BOTTOM_RIGHT, -kPad, -6);
            lv_obj_add_event_cb(next, [](lv_event_t* e) {
                haptic();
                lv_async_call([](void* u) { static_cast<AddShellyPage*>(u)->showName(); }, lv_event_get_user_data(e));
            }, LV_EVENT_CLICKED, this);
        }

        // Confirmation before cutting power to something that is using it.
        confirm_ = surface(root_, 296, 50, 12);
        lv_obj_set_pos(confirm_, 12, 122);
        lv_obj_remove_flag(confirm_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_border_width(confirm_, 1, 0);
        lv_obj_set_style_border_color(confirm_, c(kWarning), 0);
        char w[16], msg[48];
        formatWatts(f.powerDw, w, sizeof(w));
        snprintf(msg, sizeof(msg), "It's using %s.\nTurn it off?", w);
        lv_obj_t* ct = label(confirm_, msg, fCaption(), kText);
        lv_obj_align(ct, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_t* cancel = pill(confirm_, nullptr, "Cancel", 66, 34);
        lv_obj_align(cancel, LV_ALIGN_RIGHT_MID, -82, 0);
        lv_obj_add_event_cb(cancel, [](lv_event_t* e) {
            haptic();
            auto* p = static_cast<AddShellyPage*>(lv_event_get_user_data(e));
            if (p->confirm_) lv_obj_add_flag(p->confirm_, LV_OBJ_FLAG_HIDDEN);
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* off = pill(confirm_, nullptr, "Turn off", 72, 34);
        lv_obj_set_style_bg_color(off, c(kWarning), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(off, 0), c(kBg), 0);
        lv_obj_align(off, LV_ALIGN_RIGHT_MID, -6, 0);
        lv_obj_add_event_cb(off, [](lv_event_t* e) {
            haptic();
            static_cast<AddShellyPage*>(lv_event_get_user_data(e))->sendTest(false);
        }, LV_EVENT_CLICKED, this);
        lv_obj_add_flag(confirm_, LV_OBJ_FLAG_HIDDEN);
    }

    static void onTest(lv_event_t* e) {
        auto* p = static_cast<AddShellyPage*>(lv_event_get_user_data(e));
        haptic();
        const ShellyFound& f = p->found_[p->sel_].f;
        const bool turnOn = !(f.statusOk && f.output);
        if (!turnOn && f.hasMeter && f.powerDw >= 50) {
            if (p->confirm_) lv_obj_remove_flag(p->confirm_, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        p->sendTest(turnOn);
    }

    void sendTest(bool on) {
        if (appIndex_[sel_] < 0) return;
        testing_ = true;
        testStarted_ = millis();
        app().testShelly(appIndex_[sel_], on);
        lv_async_call([](void* u) { static_cast<AddShellyPage*>(u)->showDetail(); }, this);
    }

    // ------------------------------------------------------------ name

    void showName() {
        stage_ = Stage::Name;
        clearRoot();
        lv_obj_t* b = backButton(root_);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        MultiTapInput::Options o;
        o.placeholder = "Name, e.g. Freezer";
        o.action = "Add";
        o.minLength = 1;
        o.maxLength = kNameLen - 1;
        o.hint = "Name it";
        input_ = new MultiTapInput();
        input_->create(root_, 0, 48, o, onNameDone, this);
        input_->setText(found_[sel_].f.name);
    }

    static void onNameDone(void* ctx) {
        auto* p = static_cast<AddShellyPage*>(ctx);
        copyStr(p->name_, p->input_->text());
        lv_async_call([](void* u) { static_cast<AddShellyPage*>(u)->save(); }, p);
    }

    void save() {
        const ShellyFound& f = found_[sel_].f;
        DeviceConfig d;
        copyStr(d.id, f.id);
        copyStr(d.name, name_[0] ? name_ : displayName(f));
        d.type = f.type;
        d.driver = DriverType::Shelly;
        copyStr(d.host, f.ip);
        d.port = 80;
        snprintf(d.protocolVersion, sizeof(d.protocolVersion), "%u", f.gen);
        copyStr(d.profile, "shelly-switch");
        int idx = -1;
        configService().mutate([&](AppConfig& cfg) {
            idx = cfg.upsertDevice(d);
            return idx >= 0;
        });
        if (idx < 0) {
            board().haptic(Haptic::Error);
            showMessage(HD_ICON_CIRCLE_ALERT, "Couldn't add it", "Home Deck is full (16 devices).");
            return;
        }
        app().reloadConfig();
        found_[sel_].added = true;
        showDone();
    }

    void showDone() {
        stage_ = Stage::Done;
        board().haptic(Haptic::Success);
        board().led(LedSignal::Success);
        header("Device added");
        lv_obj_t* col = column(44);
        lv_obj_t* circle = iconCircle(col, 56, HD_ICON_CHECK, &hd_icons_32);
        lv_obj_set_style_bg_color(circle, c(kSuccess), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kBg), 0);
        char msg[48];
        snprintf(msg, sizeof(msg), "%s is ready", name_);
        lv_obj_t* t = label(col, msg, fHeading(), kText);
        oneLine(t, 290);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
        const ShellyFound& f = found_[sel_].f;
        char sub[56];
        snprintf(sub, sizeof(sub), "Local control \xE2\x80\xA2 Shelly Gen %u \xE2\x80\xA2 %s", f.gen, f.ip);
        label(col, sub, fCaption(), kText2);
        lv_obj_t* row = box(col);
        lv_obj_set_size(row, 300, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_t* another = pill(row, HD_ICON_PLUS, "Add another", 130, 36);
        lv_obj_add_event_cb(another, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) {
                auto* p = static_cast<AddShellyPage*>(u);
                p->loadFound();
                p->showList();
            }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* done = primaryPill(row, HD_ICON_HOUSE, "Done", 110);
        lv_obj_add_event_cb(done, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { replace(PageId::Home); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);
    }

    static void onBack(lv_event_t* e) {
        auto* p = static_cast<AddShellyPage*>(lv_event_get_user_data(e));
        haptic();
        lv_async_call([](void* u) {
            auto* pg = static_cast<AddShellyPage*>(u);
            switch (pg->stage_) {
                case Stage::Detail: pg->testing_ = false; pg->showList(); break;
                case Stage::Name: pg->showDetail(); break;
                case Stage::Done: pg->loadFound(); pg->showList(); break;
                default: back(); break;
            }
        }, p);
    }

    lv_obj_t* root_ = nullptr;
    lv_obj_t* confirm_ = nullptr;
    MultiTapInput* input_ = nullptr;
    Stage stage_ = Stage::Scan;
    Entry found_[kMaxShelly] = {};
    int appIndex_[kMaxShelly] = {};
    int count_ = 0;
    int sel_ = 0;
    bool testing_ = false;
    uint32_t testStarted_ = 0;
    char name_[kNameLen] = {};
};

}  // namespace

Page* createAddShellyPage() { return new AddShellyPage(); }

}  // namespace ui
}  // namespace hd
