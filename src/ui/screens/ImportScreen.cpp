// "Import from Smart Life": user code -> QR -> scan in the Smart Life app ->
// pick devices -> added with their names and local keys.
#include <Arduino.h>

#include <cstdio>
#include <cstring>

#include "cloud/SmartLifeImport.h"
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

DeviceType typeForCategory(const char* c) {
    static const char* lights[] = {"dj", "dd", "xdd", "fwd", "dc", "tgq", "tgkg", "fsd"};
    static const char* fans[] = {"fs", "fskg"};
    static const char* plugs[] = {"cz", "pc", "kg", "tdq", "dlq", "cl"};
    for (const char* x : fans) if (!strcmp(c, x)) return DeviceType::Fan;  // check fans before "fsd" light-fan
    for (const char* x : lights) if (!strcmp(c, x)) return DeviceType::Light;
    for (const char* x : plugs) if (!strcmp(c, x)) return DeviceType::Plug;
    return DeviceType::Unknown;
}

const char* profileFor(DeviceType t) {
    switch (t) {
        case DeviceType::Light: return "feit-rgbw-v1";
        case DeviceType::Fan: return "tuya-fan-generic";
        default: return "tuya-switch-generic";
    }
}

lv_obj_t* spinner(lv_obj_t* parent, uint32_t color) {
    lv_obj_t* sp = lv_spinner_create(parent);
    lv_obj_set_size(sp, 44, 44);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(sp, c(kRaised), LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(sp, c(color), LV_PART_INDICATOR);
    return sp;
}

class ImportPage : public Page {
public:
    bool isRoot() const override { return false; }
    bool rebuildOnConfigChange() const override { return false; }

    ~ImportPage() override {
        delete input_;
        smartLifeImport().cancel();
        smartLifeImport().wipe();
    }

    void build(lv_obj_t* root) override {
        root_ = root;
        showIntro();
    }

    void onEvent(const AppEvent& e) override {
        if (e.kind == EventKind::ImportUpdate) {
            render();
        } else if (e.kind == EventKind::DiscoveredList && stage_ == Stage::Pick) {
            markDiscovered();
            showPick();
        }
    }

private:
    enum class Stage { Intro, Code, Progress, Qr, Pick, Failed };
    static constexpr int kMax = SmartLifeImport::kMaxDevices;

    void clearRoot() {
        delete input_;
        input_ = nullptr;
        lv_obj_clean(root_);
    }

    void header(const char* title) {
        clearRoot();
        lv_obj_t* bar = box(root_);
        lv_obj_set_size(bar, kScreenW, 44);
        lv_obj_t* b = backButton(bar);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { back(); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* t = label(bar, title, fTitle(), kText);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 48, 0);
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

    lv_obj_t* primary(lv_obj_t* parent, const char* glyph, const char* text, int w) {
        lv_obj_t* p = pill(parent, glyph, text, w, 38);
        lv_obj_set_style_bg_color(p, c(kLight), 0);
        for (uint32_t i = 0; i < lv_obj_get_child_count(p); ++i) {
            lv_obj_set_style_text_color(lv_obj_get_child(p, i), c(kBg), 0);
        }
        return p;
    }

    // ---- intro
    void showIntro() {
        stage_ = Stage::Intro;
        header("Import from Smart Life");
        lv_obj_t* col = column(44);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(col, 16, 0);
        lv_obj_set_style_pad_row(col, 6, 0);
        const char* steps[3] = {"In Smart Life: Me > Settings >\nAccount and Security > User Code",
                                "Enter that code here",
                                "Scan the QR code with Smart Life"};
        for (int i = 0; i < 3; ++i) {
            lv_obj_t* row = box(col);
            lv_obj_set_size(row, 288, i == 0 ? 34 : 20);
            lv_obj_t* n = label(row, "", fCaption(), kBg);
            lv_label_set_text_fmt(n, "%d", i + 1);
            lv_obj_set_size(n, 20, 20);
            lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_pad_top(n, 3, 0);
            lv_obj_set_style_radius(n, 10, 0);
            lv_obj_set_style_bg_color(n, c(kLight), 0);
            lv_obj_set_style_bg_opa(n, LV_OPA_COVER, 0);
            lv_obj_align(n, LV_ALIGN_TOP_LEFT, 0, 0);
            lv_obj_t* t = label(row, steps[i], fCaption(), kText);
            lv_obj_align(t, LV_ALIGN_TOP_LEFT, 30, 2);
        }
        lv_obj_t* note = label(col, "Only used to copy names and keys. Your devices\nare still controlled locally over Wi-Fi.",
                               fCaption(), kMuted);
        lv_obj_set_style_margin_top(note, 2, 0);
        lv_obj_t* go = primary(col, nullptr, "Enter user code", 170);
        lv_obj_set_style_margin_left(go, 59, 0);
        lv_obj_add_event_cb(go, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) { static_cast<ImportPage*>(u)->showCode(); }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
        if (!model().wifiUp) {
            lv_obj_add_state(go, LV_STATE_DISABLED);
            lv_obj_set_style_opa(go, LV_OPA_40, 0);
        }
    }

    // ---- user code
    void showCode() {
        stage_ = Stage::Code;
        clearRoot();
        lv_obj_t* b = backButton(root_);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) { static_cast<ImportPage*>(u)->showIntro(); }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
        MultiTapInput::Options o;
        o.placeholder = "Smart Life user code";
        o.action = "Next";
        o.minLength = 4;
        o.maxLength = 20;
        o.hint = "Me > Settings > Account and Security";
        input_ = new MultiTapInput();
        input_->create(root_, 0, 48, o, [](void* ctx) {
            auto* p = static_cast<ImportPage*>(ctx);
            copyStr(p->code_, p->input_->text());
            lv_async_call([](void* u) {
                auto* pg = static_cast<ImportPage*>(u);
                if (!smartLifeImport().start(pg->code_, [] { app().postImportUpdate(); })) {
                    toast("Import already running", false);
                    return;
                }
                pg->render();
            }, p);
        }, this);
    }

    // ---- driven by import phase
    void render() {
        switch (smartLifeImport().phase()) {
            case SmartLifeImport::Phase::RequestingQr: showProgress("Asking Tuya for a QR code..."); break;
            case SmartLifeImport::Phase::WaitingForScan: showQr(); break;
            case SmartLifeImport::Phase::Fetching: showProgress("Importing your devices..."); break;
            case SmartLifeImport::Phase::Done:
                loadImported();
                app().requestDiscovered();
                showPick();
                break;
            case SmartLifeImport::Phase::Failed: showFailed(smartLifeImport().error()); break;
            default: break;
        }
    }

    void showProgress(const char* text) {
        stage_ = Stage::Progress;
        header("Import from Smart Life");
        lv_obj_t* col = column(44);
        spinner(col, kLight);
        label(col, text, fBody(), kText);
    }

    void showQr() {
        stage_ = Stage::Qr;
        header("Scan with Smart Life");
        lv_obj_t* frame = box(root_);
        lv_obj_set_size(frame, 158, 158);
        lv_obj_set_pos(frame, 12, 50);
        lv_obj_set_style_bg_color(frame, c(0xFFFFFF), 0);
        lv_obj_set_style_bg_opa(frame, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(frame, 10, 0);
        lv_obj_t* qr = lv_qrcode_create(frame);
        lv_qrcode_set_size(qr, 142);
        lv_qrcode_set_dark_color(qr, c(0x000000));
        lv_qrcode_set_light_color(qr, c(0xFFFFFF));
        const char* data = smartLifeImport().qrData();
        lv_qrcode_update(qr, data, strlen(data));
        lv_obj_center(qr);

        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 182, 52);
        lv_obj_set_size(col, 130, 150);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(col, 8, 0);
        const char* steps[4] = {"Open Smart Life", "Tap  +  then Scan", "Scan this code", "Tap Confirm"};
        for (int i = 0; i < 4; ++i) {
            lv_obj_t* l = label(col, "", fCaption(), i == 2 ? kLight : kText);
            lv_label_set_text_fmt(l, "%d.  %s", i + 1, steps[i]);
        }
        lv_obj_t* wait = box(col);
        lv_obj_set_size(wait, 130, 26);
        lv_obj_t* sp = lv_spinner_create(wait);
        lv_obj_set_size(sp, 18, 18);
        lv_obj_set_style_arc_width(sp, 2, LV_PART_MAIN);
        lv_obj_set_style_arc_color(sp, c(kRaised), LV_PART_MAIN);
        lv_obj_set_style_arc_width(sp, 2, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(sp, c(kLight), LV_PART_INDICATOR);
        lv_obj_align(sp, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t* w = label(wait, "Waiting...", fCaption(), kMuted);
        lv_obj_align(w, LV_ALIGN_LEFT_MID, 26, 0);
    }

    void showFailed(const char* why) {
        stage_ = Stage::Failed;
        board().haptic(Haptic::Error);
        header("Import didn't work");
        lv_obj_t* col = column(44);
        lv_obj_t* circle = iconCircle(col, 52, HD_ICON_CIRCLE_ALERT, &hd_icons_24);
        lv_obj_set_style_bg_color(circle, c(0x3A2326), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kError), 0);
        lv_obj_t* l = label(col, why, fCaption(), kText2);
        lv_obj_set_width(l, 280);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* again = primary(col, HD_ICON_REFRESH_CW, "Try again", 140);
        lv_obj_add_event_cb(again, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) { static_cast<ImportPage*>(u)->showCode(); }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
    }

    // ---- pick devices
    struct Item {
        int src;
        DeviceType type;
        bool selected;
        bool added;
        bool onLan;
        char ip[16];
        char version[6];
        char productKey[24];
    };

    void loadImported() {
        const SmartLifeImport& imp = smartLifeImport();
        count_ = 0;
        for (int i = 0; i < imp.count() && count_ < kMax; ++i) {
            Item& it = items_[count_++];
            it = Item{};
            it.src = i;
            it.type = typeForCategory(imp.device(i).category);
            it.added = model().indexOf(imp.device(i).id) >= 0;
            it.selected = false;
        }
        markDiscovered();
    }

    void markDiscovered() {
        int n = 0;
        const DiscoveredDevice* d = app().discovered(n);
        for (int k = 0; k < count_; ++k) {
            Item& it = items_[k];
            const ImportedDevice& dev = smartLifeImport().device(it.src);
            for (int j = 0; j < n; ++j) {
                if (!strcmp(d[j].id, dev.id)) {
                    it.onLan = true;
                    copyStr(it.ip, d[j].ip);
                    copyStr(it.version, d[j].version);
                    copyStr(it.productKey, d[j].productKey);
                }
            }
            // Pre-select what is actually here and controllable.
            if (!touched_) it.selected = it.onLan && !it.added && it.type != DeviceType::Unknown;
        }
    }

    void showPick() {
        stage_ = Stage::Pick;
        header("Your devices");
        lv_obj_t* col = box(root_);
        lv_obj_set_pos(col, 0, 44);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_) - 44 - 46);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 6, 0);
        makeScrollable(col);
        if (count_ == 0) label(col, "No devices with local keys found in this account.", fCaption(), kText2);
        int selected = 0;
        for (int k = 0; k < count_; ++k) {
            const Item& it = items_[k];
            const ImportedDevice& dev = smartLifeImport().device(it.src);
            lv_obj_t* row = surface(col, 296, 46, 12);
            const bool usable = !it.added && it.type != DeviceType::Unknown;
            if (usable) lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            if (it.selected) ++selected;
            lv_obj_t* ic = icon(row, glyphFor(it.type), &hd_icons_20, usable ? accentFor(it.type) : kMuted);
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
            lv_obj_t* name = label(row, dev.name, fBody(), usable ? kText : kMuted);
            oneLine(name, 190);
            lv_obj_align(name, LV_ALIGN_TOP_LEFT, 42, 5);
            char sub[48];
            if (it.added) {
                snprintf(sub, sizeof(sub), "Already added");
            } else if (it.type == DeviceType::Unknown) {
                snprintf(sub, sizeof(sub), "Not supported yet (%s)", dev.category);
            } else if (it.onLan) {
                snprintf(sub, sizeof(sub), "On this network \xE2\x80\xA2 %s", it.ip);
            } else {
                snprintf(sub, sizeof(sub), "Not seen here \xE2\x80\xA2 %s", dev.home);
            }
            lv_obj_t* s = label(row, sub, fCaption(), it.onLan && usable ? kText2 : kMuted);
            oneLine(s, 200);
            lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 42, -5);
            if (usable) {
                lv_obj_t* chk = box(row);
                lv_obj_set_size(chk, 24, 24);
                lv_obj_align(chk, LV_ALIGN_RIGHT_MID, -12, 0);
                lv_obj_set_style_radius(chk, 12, 0);
                lv_obj_set_style_border_width(chk, it.selected ? 0 : 2, 0);
                lv_obj_set_style_border_color(chk, c(kBorder), 0);
                lv_obj_set_style_bg_color(chk, c(kLight), 0);
                lv_obj_set_style_bg_opa(chk, it.selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
                if (it.selected) lv_obj_center(icon(chk, HD_ICON_CHECK, &hd_icons_16, kBg));
                lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(k)));
                lv_obj_add_event_cb(row, [](lv_event_t* e) {
                    auto* p = static_cast<ImportPage*>(lv_event_get_user_data(e));
                    const int k = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
                    haptic();
                    p->touched_ = true;
                    p->items_[k].selected = !p->items_[k].selected;
                    lv_async_call([](void* u) {
                        auto* pg = static_cast<ImportPage*>(u);
                        const int32_t y = lv_obj_get_scroll_y(lv_obj_get_child(pg->root_, 1));
                        pg->showPick();
                        lv_obj_scroll_to_y(lv_obj_get_child(pg->root_, 1), y, LV_ANIM_OFF);
                    }, p);
                }, LV_EVENT_CLICKED, this);
            }
        }
        lv_obj_t* footer = box(root_);
        lv_obj_set_size(footer, kScreenW, 46);
        lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, 0);
        char btn[32];
        snprintf(btn, sizeof(btn), selected == 1 ? "Add 1 device" : "Add %d devices", selected);
        lv_obj_t* add = primary(footer, HD_ICON_PLUS, btn, 200);
        lv_obj_center(add);
        if (!selected) lv_obj_set_style_opa(add, LV_OPA_40, 0);
        lv_obj_add_event_cb(add, [](lv_event_t* e) {
            auto* p = static_cast<ImportPage*>(lv_event_get_user_data(e));
            haptic();
            lv_async_call([](void* u) { static_cast<ImportPage*>(u)->addSelected(); }, p);
        }, LV_EVENT_CLICKED, this);
    }

    void addSelected() {
        int added = 0;
        bool full = false;
        for (int k = 0; k < count_; ++k) {
            const Item& it = items_[k];
            if (!it.selected || it.added) continue;
            const ImportedDevice& dev = smartLifeImport().device(it.src);
            DeviceConfig d;
            copyStr(d.id, dev.id);
            copyStr(d.name, dev.name);
            d.type = it.type;
            d.driver = DriverType::TuyaLAN;
            copyStr(d.host, it.ip);                 // empty -> filled in by discovery
            copyStr(d.protocolVersion, it.version); // empty -> filled in by discovery
            copyStr(d.profile, profileFor(it.type));
            copyStr(d.credentialRef, credentialRefFor(d.id).c_str());
            profiles::productPreset(it.productKey, d.params);
            if (!CredentialStore::setKey(d.credentialRef, d.id, dev.key)) continue;
            int idx = -1;
            configService().mutate([&](AppConfig& cfg) {
                idx = cfg.upsertDevice(d);
                return idx >= 0;
            });
            if (idx < 0) {
                CredentialStore::removeKey(d.credentialRef);
                full = true;
                break;
            }
            ++added;
        }
        smartLifeImport().wipe();
        if (!added) {
            toast(full ? "Home Deck is full (16 devices)" : "Nothing added", false);
            return;
        }
        board().haptic(Haptic::Success);
        char msg[48];
        snprintf(msg, sizeof(msg), added == 1 ? "1 device added" : "%d devices added", added);
        toast(msg, true);
        app().reloadConfig();
        replace(PageId::Home);
    }

    lv_obj_t* root_ = nullptr;
    MultiTapInput* input_ = nullptr;
    Stage stage_ = Stage::Intro;
    char code_[24] = {};
    Item items_[kMax] = {};
    int count_ = 0;
    bool touched_ = false;
};

}  // namespace

Page* createImportPage() { return new ImportPage(); }

}  // namespace ui
}  // namespace hd
