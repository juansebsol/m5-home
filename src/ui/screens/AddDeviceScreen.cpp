// On-screen device onboarding:
//   pick a discovered Tuya device -> choose its type -> name it ->
//   enter its local key -> Home Deck connects and verifies the key.
//
// Verification: protocol 3.3/3.4 status replies are encrypted, so a decoded
// status proves the key. Protocol 3.1 status replies are plaintext, so for
// those a harmless authenticated write (re-sending the current power state)
// is used — a wrong key makes the device reject it.
#include <Arduino.h>

#include <cstdio>
#include <cstring>

#include "hardware/Board.h"
#include "profiles/Profile.h"
#include "storage/Storage.h"
#include "ui/Ui.h"
#include "ui/UiInternal.h"
#include "ui/components/MultiTapInput.h"

namespace hd {
namespace ui {

using namespace theme;

namespace {

constexpr uint32_t kVerifyTimeoutMs = 20000;

// Product keys we have confirmed against real hardware.
const char* knownProduct(const char* productKey, DeviceType& type) {
    if (!strcmp(productKey, "MQbuNaeaHJPSW5SC")) {  // Feit Electric "Color Lights" (BPA800/RGBW/AG/2)
        type = DeviceType::Light;
        return "Feit color bulb";
    }
    type = DeviceType::Unknown;
    return nullptr;
}

const char* profileFor(DeviceType t) {
    switch (t) {
        case DeviceType::Light: return "feit-rgbw-v1";
        case DeviceType::Fan: return "tuya-fan-generic";
        default: return "tuya-switch-generic";
    }
}

class AddDevicePage : public Page {
public:
    bool isRoot() const override { return false; }
    bool rebuildOnConfigChange() const override { return false; }

    ~AddDevicePage() override {
        delete input_;
        memset(key_, 0, sizeof(key_));
    }

    void build(lv_obj_t* root) override {
        root_ = root;
        showPick();
        app().requestDiscovered();
    }

    void tick(uint32_t now) override {
        if (stage_ == Stage::Pick && now - lastListRequest_ > 4000) {
            lastListRequest_ = now;
            app().requestDiscovered();
        }
        if (stage_ == Stage::Verify) verifyTick(now);
    }

    void onEvent(const AppEvent& e) override {
        if (e.kind == EventKind::DiscoveredList && stage_ == Stage::Pick) {
            loadDiscovered();
            showPick();
        } else if (e.kind == EventKind::CommandResult && stage_ == Stage::Verify && e.token && e.token == authToken_) {
            authToken_ = 0;
            if (e.ok) {
                showSuccess();
            } else {
                showFailure("The device rejected the key. Check it in the Tuya API Explorer and try again.");
            }
        }
    }

private:
    enum class Stage { Pick, Type, Name, Key, Verify, Done };

    struct Candidate {
        DiscoveredDevice dev;
        bool added;
        const char* product;
        DeviceType suggested;
    };

    // ------------------------------------------------------------ helpers

    void clearRoot() {
        delete input_;
        input_ = nullptr;
        lv_obj_clean(root_);
    }

    lv_obj_t* header(const char* title, const char* step) {
        clearRoot();
        lv_obj_t* bar = box(root_);
        lv_obj_set_size(bar, kScreenW, 44);
        lv_obj_t* b = backButton(bar);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        lv_obj_t* t = label(bar, title, fTitle(), kText);
        oneLine(t, 190);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 48, 0);
        if (step) {
            lv_obj_t* s = label(bar, step, fCaption(), kMuted);
            lv_obj_align(s, LV_ALIGN_RIGHT_MID, -kPad, 0);
        }
        return bar;
    }

    lv_obj_t* centeredColumn(int top) {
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
        lv_obj_set_style_bg_color(p, c(kLight), 0);
        for (uint32_t i = 0; i < lv_obj_get_child_count(p); ++i) {
            lv_obj_set_style_text_color(lv_obj_get_child(p, i), c(kBg), 0);
        }
        return p;
    }

    void loadDiscovered() {
        int n = 0;
        const DiscoveredDevice* d = app().discovered(n);
        count_ = 0;
        // Not-yet-added devices first.
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < n && count_ < kMaxDiscovered; ++i) {
                const bool added = model().indexOf(d[i].id) >= 0;
                if (added != (pass == 1)) continue;
                Candidate& c = cands_[count_++];
                c.dev = d[i];
                c.added = added;
                c.product = knownProduct(d[i].productKey, c.suggested);
            }
        }
        loaded_ = true;
    }

    // ------------------------------------------------------------ 1. pick

    void showPick() {
        stage_ = Stage::Pick;
        header("Add a device", "1 of 4");
        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 0, 44);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_) - 44);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 6, 0);
        lv_obj_set_style_pad_bottom(col, 8, 0);
        makeScrollable(col);

        // Easiest path: import names + keys from Smart Life.
        lv_obj_t* imp = surface(col, 296, 50, 12);
        lv_obj_add_flag(imp, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(imp, c(kLightTint), 0);
        lv_obj_set_style_border_width(imp, 1, 0);
        lv_obj_set_style_border_color(imp, c(kLight), 0);
        lv_obj_set_style_border_opa(imp, LV_OPA_40, 0);
        lv_obj_t* ii = icon(imp, HD_ICON_SPARKLES, &hd_icons_20, kLight);
        lv_obj_align(ii, LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_t* it = label(imp, "Import from Smart Life", fBody(), kText);
        lv_obj_align(it, LV_ALIGN_TOP_LEFT, 42, 7);
        lv_obj_t* is = label(imp, "Names and keys, no typing", fCaption(), kText2);
        lv_obj_align(is, LV_ALIGN_BOTTOM_LEFT, 42, -7);
        lv_obj_t* ich = icon(imp, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kLight);
        lv_obj_align(ich, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_add_event_cb(imp, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { replace(PageId::SmartLifeImport); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);

        // Shelly: found on the network, no account or key.
        lv_obj_t* sh = surface(col, 296, 50, 12);
        lv_obj_add_flag(sh, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t* si = icon(sh, HD_ICON_PLUG, &hd_icons_20, kSuccess);
        lv_obj_align(si, LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_t* stt = label(sh, "Shelly devices", fBody(), kText);
        lv_obj_align(stt, LV_ALIGN_TOP_LEFT, 42, 7);
        lv_obj_t* ss = label(sh, "Find on your network, no account", fCaption(), kText2);
        lv_obj_align(ss, LV_ALIGN_BOTTOM_LEFT, 42, -7);
        lv_obj_t* sch = icon(sh, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
        lv_obj_align(sch, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_add_event_cb(sh, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { navigate(PageId::AddShelly); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);

        // Infrared: learn buttons from any remote (needs the M5 IR unit).
        lv_obj_t* irr = surface(col, 296, 50, 12);
        lv_obj_add_flag(irr, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t* iri = icon(irr, HD_ICON_TV, &hd_icons_20, kRemote);
        lv_obj_align(iri, LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_t* irt = label(irr, "IR remote", fBody(), kText);
        lv_obj_align(irt, LV_ALIGN_TOP_LEFT, 42, 7);
        lv_obj_t* irs = label(irr, "TV, soundbar... learn its buttons", fCaption(), kText2);
        lv_obj_align(irs, LV_ALIGN_BOTTOM_LEFT, 42, -7);
        lv_obj_t* irch = icon(irr, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
        lv_obj_align(irch, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_add_event_cb(irr, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { navigate(PageId::AddRemote); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);

        if (!loaded_ || count_ == 0) {
            lv_obj_t* sp = lv_spinner_create(col);
            lv_obj_set_size(sp, 32, 32);
            lv_obj_set_style_margin_top(sp, 24, 0);
            lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
            lv_obj_set_style_arc_color(sp, c(kRaised), LV_PART_MAIN);
            lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
            lv_obj_set_style_arc_color(sp, c(kLight), LV_PART_INDICATOR);
            label(col, model().wifiUp ? "Listening for devices on your network..." : "Connect to Wi-Fi first", fCaption(),
                  kText2);
            return;
        }
        lv_obj_t* hint = label(col, "Other Tuya devices (device ID + local key):", fCaption(), kMuted);
        lv_obj_set_width(hint, 296);
        for (int i = 0; i < count_; ++i) {
            const Candidate& cd = cands_[i];
            lv_obj_t* row = surface(col, 296, 50, 12);
            if (!cd.added) lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            const char* glyph = cd.suggested == DeviceType::Light ? HD_ICON_LIGHTBULB : HD_ICON_ZAP;
            lv_obj_t* ic = icon(row, glyph, &hd_icons_20, cd.added ? kMuted : (cd.product ? kLight : kText2));
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
            lv_obj_t* title = label(row, cd.product ? cd.product : "Tuya device", fBody(), cd.added ? kMuted : kText);
            lv_obj_align(title, LV_ALIGN_TOP_LEFT, 42, 7);
            lv_obj_t* id = label(row, cd.dev.id, fCaption(), cd.added ? kMuted : kText2);
            lv_obj_align(id, LV_ALIGN_BOTTOM_LEFT, 42, -7);
            char meta[32];
            const char* lastDot = strrchr(cd.dev.ip, '.');
            snprintf(meta, sizeof(meta), "%s v%s", cd.added ? "Added \xE2\x80\xA2" : (lastDot ? lastDot : ""), cd.dev.version);
            lv_obj_t* m = label(row, meta, fCaption(), cd.added ? kSuccess : kMuted);
            lv_obj_align(m, LV_ALIGN_TOP_RIGHT, -10, 8);
            lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(row, onPick, LV_EVENT_CLICKED, this);
        }
    }

    static void onPick(lv_event_t* e) {
        auto* p = static_cast<AddDevicePage*>(lv_event_get_user_data(e));
        const int i = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        if (p->cands_[i].added) return;
        haptic();
        p->sel_ = p->cands_[i];
        p->type_ = p->sel_.suggested;
        p->existedBefore_ = model().indexOf(p->sel_.dev.id) >= 0;
        lv_async_call([](void* u) { static_cast<AddDevicePage*>(u)->showType(); }, p);
    }

    // ------------------------------------------------------------ 2. type

    void showType() {
        stage_ = Stage::Type;
        header("What is it?", "2 of 4");
        lv_obj_t* row = box(root_);
        lv_obj_set_size(row, 300, 104);
        lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 56);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        struct T { DeviceType t; const char* glyph; const char* name; uint32_t accent; } types[3] = {
            {DeviceType::Light, HD_ICON_LIGHTBULB, "Light", kLight},
            {DeviceType::Fan, HD_ICON_FAN, "Fan", kFan},
            {DeviceType::Plug, HD_ICON_PLUG, "Plug", kSuccess}};
        for (int k = 0; k < 3; ++k) {
            const bool on = type_ == types[k].t;
            lv_obj_t* tile = surface(row, 94, 100, 14);
            lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_border_width(tile, on ? 2 : 0, 0);
            lv_obj_set_style_border_color(tile, c(types[k].accent), 0);
            lv_obj_t* circle = iconCircle(tile, 46, types[k].glyph, &hd_icons_24);
            lv_obj_align(circle, LV_ALIGN_TOP_MID, 0, 12);
            lv_obj_set_style_bg_color(circle, c(on ? types[k].accent : kRaised), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(on ? kBg : kText2), 0);
            lv_obj_t* l = label(tile, types[k].name, fBody(), on ? kText : kText2);
            lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -10);
            lv_obj_set_user_data(tile, reinterpret_cast<void*>(intptr_t(types[k].t)));
            lv_obj_add_event_cb(tile, onType, LV_EVENT_CLICKED, this);
        }
        const char* note = type_ == DeviceType::Fan
                               ? "Fan controls are mapped after setup, once\nHome Deck has read the fan's real datapoints."
                               : (sel_.product ? "Recognised from its product ID." : "Pick what this device controls.");
        lv_obj_t* n = label(root_, note, fCaption(), kMuted);
        lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 166);
        if (type_ != DeviceType::Unknown) {
            lv_obj_t* next = primaryPill(root_, nullptr, "Next", 120);
            lv_obj_align(next, LV_ALIGN_BOTTOM_RIGHT, -kPad, -6);
            lv_obj_add_event_cb(next, [](lv_event_t* e) {
                haptic();
                lv_async_call([](void* u) { static_cast<AddDevicePage*>(u)->showName(); }, lv_event_get_user_data(e));
            }, LV_EVENT_CLICKED, this);
            lv_obj_align(n, LV_ALIGN_BOTTOM_LEFT, kPad, -14);
            lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_LEFT, 0);
        }
    }

    static void onType(lv_event_t* e) {
        auto* p = static_cast<AddDevicePage*>(lv_event_get_user_data(e));
        haptic();
        p->type_ = DeviceType(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        lv_async_call([](void* u) { static_cast<AddDevicePage*>(u)->showType(); }, p);
    }

    // ------------------------------------------------------------ 3. name

    void showName() {
        stage_ = Stage::Name;
        clearRoot();
        lv_obj_t* b = backButton(root_);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        MultiTapInput::Options o;
        o.placeholder = type_ == DeviceType::Light ? "Name, e.g. Left Lamp" : (type_ == DeviceType::Fan ? "Name, e.g. Tower Fan" : "Name this device");
        o.action = "Next";
        o.minLength = 1;
        o.maxLength = kNameLen - 1;
        o.hint = "Step 3 of 4: name it";
        input_ = new MultiTapInput();
        input_->create(root_, 0, 48, o, onNameDone, this);
    }

    static void onNameDone(void* ctx) {
        auto* p = static_cast<AddDevicePage*>(ctx);
        copyStr(p->name_, p->input_->text());
        lv_async_call([](void* u) { static_cast<AddDevicePage*>(u)->showKey(); }, p);
    }

    // ------------------------------------------------------------ 4. key

    void showKey() {
        stage_ = Stage::Key;
        clearRoot();
        lv_obj_t* b = backButton(root_);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        MultiTapInput::Options o;
        o.placeholder = "Local key";
        o.action = "Add";
        o.secret = true;
        o.minLength = 16;
        o.maxLength = 16;
        o.showCount = true;
        o.hint = "Step 4 of 4: local key";
        input_ = new MultiTapInput();
        input_->create(root_, 0, 48, o, onKeyDone, this);
    }

    static void onKeyDone(void* ctx) {
        auto* p = static_cast<AddDevicePage*>(ctx);
        copyStr(p->key_, p->input_->text());
        lv_async_call([](void* u) { static_cast<AddDevicePage*>(u)->save(); }, p);
    }

    void save() {
        DeviceConfig d;
        const int existing = model().indexOf(sel_.dev.id);
        if (existing >= 0) d = model().config->devices[existing];  // re-entering a key keeps settings
        copyStr(d.id, sel_.dev.id);
        copyStr(d.name, name_[0] ? name_ : sel_.dev.id);
        d.type = type_;
        d.driver = DriverType::TuyaLAN;
        copyStr(d.host, sel_.dev.ip);
        d.port = 6668;
        copyStr(d.protocolVersion, sel_.dev.version);
        copyStr(d.profile, profileFor(type_));
        copyStr(d.credentialRef, credentialRefFor(d.id).c_str());
        if (existing < 0) profiles::productPreset(sel_.dev.productKey, d.params);

        const bool keyOk = CredentialStore::setKey(d.credentialRef, d.id, key_);
        memset(key_, 0, sizeof(key_));
        delete input_;  // wipes the typed key from the keypad buffer
        input_ = nullptr;
        if (!keyOk) {
            showFailure("Could not store the key on this device.");
            return;
        }
        int idx = -1;
        configService().mutate([&](AppConfig& cfg) {
            idx = cfg.upsertDevice(d);
            return idx >= 0;
        });
        if (idx < 0) {
            CredentialStore::removeKey(d.credentialRef);
            showFailure("Home Deck is full (16 devices).");
            return;
        }
        app().reloadConfig();
        // Never let a previous attempt's cached state count as verification.
        const int i = model().indexOf(d.id);
        if (i >= 0) model().states[i] = DeviceState();
        startVerify();
    }

    // ------------------------------------------------------------ 5. verify

    void startVerify() {
        stage_ = Stage::Verify;
        verifyStarted_ = millis();
        authToken_ = 0;
        authSent_ = false;
        header("Connecting", nullptr);
        lv_obj_t* col = centeredColumn(44);
        lv_obj_t* sp = lv_spinner_create(col);
        lv_obj_set_size(sp, 46, 46);
        lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_color(sp, c(kRaised), LV_PART_MAIN);
        lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(sp, c(type_ == DeviceType::Fan ? kFan : kLight), LV_PART_INDICATOR);
        char msg[64];
        snprintf(msg, sizeof(msg), "Checking %s and its key...", name_);
        status_ = label(col, msg, fBody(), kText);
    }

    void verifyTick(uint32_t now) {
        const int i = model().indexOf(sel_.dev.id);
        if (i < 0) return;
        const DeviceState& s = model().states[i];
        if (s.connection == ConnectionState::AuthError) {
            showFailure("The device rejected the key. Check it in the Tuya API Explorer and try again.");
            return;
        }
        if (s.connection == ConnectionState::Error) {
            showFailure(s.lastError[0] ? s.lastError : "Setup problem.");
            return;
        }
        if (s.known && !authSent_) {
            if (isPlainStatus()) {
                // 3.1: prove the key with a no-change authenticated write.
                authSent_ = true;
                if (model().caps[i] & cap::Power) {
                    authToken_ = sendCommand(i, CommandType::SetPower, s.power ? 1 : 0);
                } else {
                    showSuccess();  // nothing writable mapped yet (e.g. fan before mapping)
                }
            } else {
                showSuccess();  // encrypted status decoded => key is correct
            }
            return;
        }
        if (now - verifyStarted_ > kVerifyTimeoutMs) {
            showFailure(s.connection == ConnectionState::Offline
                            ? "Couldn't reach the device. Is it powered on?"
                            : "No answer from the device. The key may be wrong.");
        }
    }

    bool isPlainStatus() const { return !strcmp(sel_.dev.version, "3.1"); }

    void showSuccess() {
        stage_ = Stage::Done;
        board().haptic(Haptic::Success);
        board().led(LedSignal::Success);
        header("Device added", nullptr);
        lv_obj_t* col = centeredColumn(44);
        lv_obj_t* circle = iconCircle(col, 56, HD_ICON_CHECK, &hd_icons_32);
        lv_obj_set_style_bg_color(circle, c(kSuccess), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kBg), 0);
        char msg[64];
        snprintf(msg, sizeof(msg), "%s is ready", name_);
        label(col, msg, fHeading(), kText);
        char sub[48];
        snprintf(sub, sizeof(sub), "Local control \xE2\x80\xA2 Tuya %s \xE2\x80\xA2 %s", sel_.dev.version, sel_.dev.ip);
        label(col, sub, fCaption(), kText2);
        lv_obj_t* row = box(col);
        lv_obj_set_size(row, 300, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_t* another = pill(row, HD_ICON_PLUS, "Add another", 130, 36);
        lv_obj_add_event_cb(another, [](lv_event_t* e) {
            haptic();
            auto* p = static_cast<AddDevicePage*>(lv_event_get_user_data(e));
            lv_async_call([](void* u) {
                auto* pg = static_cast<AddDevicePage*>(u);
                pg->loaded_ = false;
                pg->showPick();
                app().requestDiscovered();
            }, p);
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* done = primaryPill(row, HD_ICON_HOUSE, "Done", 110);
        lv_obj_add_event_cb(done, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { replace(PageId::Home); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);
    }

    void showFailure(const char* why) {
        stage_ = Stage::Done;
        board().haptic(Haptic::Error);
        header("Couldn't verify", nullptr);
        lv_obj_t* col = centeredColumn(44);
        lv_obj_t* circle = iconCircle(col, 52, HD_ICON_CIRCLE_ALERT, &hd_icons_24);
        lv_obj_set_style_bg_color(circle, c(0x3A2326), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kError), 0);
        lv_obj_t* l = label(col, why, fCaption(), kText2);
        lv_obj_set_width(l, 280);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* row = box(col);
        lv_obj_set_size(row, 300, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_t* cancel = pill(row, HD_ICON_X, "Cancel", 110, 36);
        lv_obj_add_event_cb(cancel, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) { static_cast<AddDevicePage*>(u)->cancelDevice(); }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* retry = primaryPill(row, HD_ICON_LOCK, "Re-enter key", 140);
        lv_obj_add_event_cb(retry, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) { static_cast<AddDevicePage*>(u)->showKey(); }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
    }

    // Removes a device that failed verification (never one that existed before).
    void cancelDevice() {
        if (!existedBefore_) {
            char ref[kIdLen];
            copyStr(ref, credentialRefFor(sel_.dev.id).c_str());
            configService().mutate([&](AppConfig& cfg) { return cfg.removeDevice(sel_.dev.id); });
            CredentialStore::removeKey(ref);
            app().reloadConfig();
        }
        loaded_ = false;
        showPick();
        app().requestDiscovered();
    }

    static void onBack(lv_event_t* e) {
        auto* p = static_cast<AddDevicePage*>(lv_event_get_user_data(e));
        haptic();
        lv_async_call([](void* u) {
            auto* pg = static_cast<AddDevicePage*>(u);
            switch (pg->stage_) {
                case Stage::Type: pg->showPick(); break;
                case Stage::Name: pg->showType(); break;
                case Stage::Key: pg->showName(); break;
                case Stage::Done:
                case Stage::Verify: pg->cancelDevice(); break;
                default: back(); break;
            }
        }, p);
    }

    lv_obj_t* root_ = nullptr;
    lv_obj_t* status_ = nullptr;
    MultiTapInput* input_ = nullptr;
    Stage stage_ = Stage::Pick;
    Candidate cands_[kMaxDiscovered] = {};
    int count_ = 0;
    bool loaded_ = false;
    uint32_t lastListRequest_ = 0;
    Candidate sel_ = {};
    DeviceType type_ = DeviceType::Unknown;
    char name_[kNameLen] = {};
    char key_[17] = {};
    bool existedBefore_ = false;
    uint32_t verifyStarted_ = 0;
    uint32_t authToken_ = 0;
    bool authSent_ = false;
};

}  // namespace

Page* createAddDevicePage() { return new AddDevicePage(); }

}  // namespace ui
}  // namespace hd
