// Infrared remotes (M5Stack IR Unit on any Grove port).
//
//   Add device -> IR remote -> name it -> remote page.
//   Remote page: tap a button to send it, "+ Learn" to add one, long-press a
//   button to re-learn or delete it.
//   Learning: pick a name -> press that button on the real remote -> Home Deck
//   shows what it caught -> Test it on the TV -> Save. Nothing is saved until
//   Save, and nothing needs reflashing: buttons live in /ir.json.
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <strings.h>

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

const char* const kPresets[] = {"Power",  "Volume up", "Volume down", "Mute", "Input", "Channel up", "Channel down",
                                "OK",     "Up",        "Down",        "Left", "Right", "Back",       "Home",
                                "Menu"};

const char* glyphForButton(const char* name) {
    struct G { const char* name; const char* glyph; } map[] = {
        {"Power", HD_ICON_POWER},          {"Volume up", HD_ICON_VOLUME_2}, {"Volume down", HD_ICON_VOLUME_1},
        {"Mute", HD_ICON_VOLUME_X},        {"Input", HD_ICON_LOG_IN},       {"Channel up", HD_ICON_CHEVRON_UP},
        {"Channel down", HD_ICON_CHEVRON_DOWN}, {"OK", HD_ICON_CIRCLE_DOT}, {"Up", HD_ICON_CHEVRON_UP},
        {"Down", HD_ICON_CHEVRON_DOWN},    {"Left", HD_ICON_CHEVRON_LEFT},  {"Right", HD_ICON_CHEVRON_RIGHT},
        {"Back", HD_ICON_UNDO_2},          {"Home", HD_ICON_HOUSE},         {"Menu", HD_ICON_MENU}};
    for (const G& g : map) {
        if (!strcasecmp(g.name, name)) return g.glyph;
    }
    return HD_ICON_CIRCLE_DOT;
}

lv_obj_t* accentPill(lv_obj_t* parent, const char* glyph, const char* text, int w, uint32_t color = kRemote) {
    lv_obj_t* p = pill(parent, glyph, text, w, 36);
    lv_obj_set_style_bg_color(p, c(color), 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(p); ++i) {
        lv_obj_set_style_text_color(lv_obj_get_child(p, i), c(kBg), 0);
    }
    return p;
}

// ======================================================================== add

class AddRemotePage : public Page {
public:
    bool isRoot() const override { return false; }
    bool rebuildOnConfigChange() const override { return false; }
    ~AddRemotePage() override { delete input_; }

    void build(lv_obj_t* root) override {
        lv_obj_t* b = backButton(root);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, [](lv_event_t*) { haptic(); back(); }, LV_EVENT_CLICKED, nullptr);
        MultiTapInput::Options o;
        o.placeholder = "Name, e.g. TV";
        o.action = "Next";
        o.minLength = 1;
        o.maxLength = kNameLen - 1;
        o.hint = "Name this remote";
        input_ = new MultiTapInput();
        input_->create(root, 0, 48, o, onDone, this);
    }

private:
    static void onDone(void* ctx) {
        auto* p = static_cast<AddRemotePage*>(ctx);
        DeviceConfig d;
        snprintf(d.id, sizeof(d.id), "ir-%08lx", (unsigned long)esp_random());
        copyStr(d.name, p->input_->text());
        d.type = DeviceType::Remote;
        d.driver = DriverType::IR;
        copyStr(d.profile, "ir-remote");
        int idx = -1;
        configService().mutate([&](AppConfig& cfg) {
            idx = cfg.upsertDevice(d);
            return idx >= 0;
        });
        if (idx < 0) {
            toast("Home Deck is full (16 devices)", false);
            return;
        }
        app().reloadConfig();
        const int i = model().indexOf(d.id);
        lv_async_call([](void* u) { replace(PageId::Remote, int(intptr_t(u))); }, reinterpret_cast<void*>(intptr_t(i)));
    }

    MultiTapInput* input_ = nullptr;
};

// ======================================================================== remote

class RemotePage : public Page {
public:
    explicit RemotePage(int index) : idx_(index) {}
    bool isRoot() const override { return false; }
    bool rebuildOnConfigChange() const override { return false; }
    ~RemotePage() override {
        if (stage_ == Stage::Listen) app().cancelIr();
        delete input_;
        if (flashTimer_) lv_timer_delete(flashTimer_);
    }

    void build(lv_obj_t* root) override {
        root_ = root;
        loadNames();
        showGrid();
    }

    void onEvent(const AppEvent& e) override {
        if (e.kind == EventKind::IrLearned && stage_ == Stage::Listen) {
            if (e.ok) {
                board().haptic(Haptic::Success);
                copyStr(captured_, e.text);
                showCaptured();
            } else {
                board().haptic(Haptic::Error);
                showNoSignal();
            }
        } else if (e.kind == EventKind::IrTestDone && stage_ == Stage::Captured) {
            toast(e.ok ? "Sent - did the TV react?" : e.text, e.ok);
        }
    }

private:
    enum class Stage { Grid, Pick, Name, Listen, Captured, Manage };

    // ------------------------------------------------------------ helpers

    const DeviceConfig& cfg() const { return model().config->devices[idx_]; }

    void loadNames() {
        count_ = 0;
        auto* buf = static_cast<IrButton*>(
            heap_caps_calloc(kMaxIrButtons, sizeof(IrButton), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!buf) return;
        count_ = IrStore::loadButtons(cfg().id, buf, kMaxIrButtons);
        for (int i = 0; i < count_; ++i) copyStr(names_[i], buf[i].name);
        free(buf);
    }

    bool learned(const char* name) const {
        for (int i = 0; i < count_; ++i) {
            if (!strcasecmp(names_[i], name)) return true;
        }
        return false;
    }

    void clearRoot() {
        delete input_;
        input_ = nullptr;
        if (flashTimer_) {
            lv_timer_delete(flashTimer_);
            flashTimer_ = nullptr;
        }
        lv_obj_clean(root_);
    }

    void header(const char* title, const char* sub) {
        clearRoot();
        lv_obj_t* bar = box(root_);
        lv_obj_set_size(bar, kScreenW, 46);
        lv_obj_t* b = backButton(bar);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        lv_obj_t* t = label(bar, title, fTitle(), kText);
        oneLine(t, 250);
        lv_obj_align(t, sub ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, 48, sub ? 5 : 0);
        if (sub) {
            lv_obj_t* s = label(bar, sub, fCaption(), kMuted);
            lv_obj_align(s, LV_ALIGN_TOP_LEFT, 48, 26);
        }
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

    lv_obj_t* buttonRow(lv_obj_t* parent) {
        lv_obj_t* row = box(parent);
        lv_obj_set_size(row, 300, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        return row;
    }

    void later(void (*fn)(RemotePage*)) {
        struct Call { RemotePage* p; void (*fn)(RemotePage*); };
        auto* call = new Call{this, fn};
        lv_async_call([](void* u) {
            auto* c = static_cast<Call*>(u);
            c->fn(c->p);
            delete c;
        }, call);
    }

    // ------------------------------------------------------------ grid

    void showGrid() {
        stage_ = Stage::Grid;
        char sub[40];
        const char port = app().irPort();
        if (port) {
            snprintf(sub, sizeof(sub), "IR remote \xE2\x80\xA2 port %c", port);
        } else {
            snprintf(sub, sizeof(sub), "IR remote");
        }
        header(cfg().name, sub);

        if (count_ == 0) {
            lv_obj_t* col = column(46);
            lv_obj_t* circle = iconCircle(col, 56, HD_ICON_TV, &hd_icons_32);
            lv_obj_set_style_bg_color(circle, c(kRemoteTint), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kRemote), 0);
            label(col, "No buttons yet", fTitle(), kText);
            label(col, "Start with Power: you'll press it on your remote.", fCaption(), kText2);
            lv_obj_t* learn = accentPill(col, HD_ICON_POWER, "Learn Power", 150);
            lv_obj_add_event_cb(learn, [](lv_event_t* e) {
                haptic();
                auto* p = static_cast<RemotePage*>(lv_event_get_user_data(e));
                copyStr(p->learning_, "Power");
                p->later([](RemotePage* pg) { pg->startListen(); });
            }, LV_EVENT_CLICKED, this);
            return;
        }

        lv_obj_t* grid = box(root_);
        lv_obj_set_pos(grid, 0, 46);
        lv_obj_set_size(grid, kScreenW, lv_obj_get_height(root_) - 46);
        lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_hor(grid, 16, 0);
        lv_obj_set_style_pad_column(grid, 6, 0);
        lv_obj_set_style_pad_row(grid, 6, 0);
        lv_obj_set_style_pad_bottom(grid, 8, 0);
        makeScrollable(grid);
        for (int i = 0; i <= count_ && i < kMaxIrButtons + 1; ++i) {
            const bool add = i == count_;
            if (add && count_ >= kMaxIrButtons) break;
            lv_obj_t* t = surface(grid, 92, 50, 12);
            lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
            if (add) {
                lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
                lv_obj_set_style_border_width(t, 1, 0);
                lv_obj_set_style_border_color(t, c(kBorder), 0);
            }
            const bool power = !add && !strcasecmp(names_[i], "Power");
            if (power) lv_obj_set_style_bg_color(t, c(kRemoteTint), 0);
            lv_obj_t* ic = icon(t, add ? HD_ICON_PLUS : glyphForButton(names_[i]), &hd_icons_20,
                                add ? kText2 : (power ? kRemote : kText));
            lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 6);
            lv_obj_t* l = label(t, add ? "Learn" : names_[i], fCaption(), add ? kText2 : kText2);
            oneLine(l, 84);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -5);
            lv_obj_set_user_data(t, reinterpret_cast<void*>(intptr_t(i)));
            if (add) {
                lv_obj_add_event_cb(t, [](lv_event_t* e) {
                    haptic();
                    static_cast<RemotePage*>(lv_event_get_user_data(e))->later([](RemotePage* pg) { pg->showPick(); });
                }, LV_EVENT_CLICKED, this);
            } else {
                lv_obj_add_event_cb(t, onSend, LV_EVENT_SHORT_CLICKED, this);
                lv_obj_add_event_cb(t, onManage, LV_EVENT_LONG_PRESSED, this);
            }
        }
        lv_obj_t* hint = label(grid, "Hold a button to re-learn or delete it", fCaption(), kMuted);
        lv_obj_set_width(hint, 288);
        lv_obj_set_style_margin_top(hint, 2, 0);
    }

    static void onSend(lv_event_t* e) {
        auto* p = static_cast<RemotePage*>(lv_event_get_user_data(e));
        lv_obj_t* tile = lv_event_get_current_target_obj(e);
        const int i = int(intptr_t(lv_obj_get_user_data(tile)));
        haptic();
        sendCommand(p->idx_, CommandType::SendIr, i);
        // Brief flash so a send is visible even though IR gives no feedback.
        if (p->flashTimer_) lv_timer_delete(p->flashTimer_);
        p->flashed_ = tile;
        lv_obj_set_style_bg_color(tile, c(kRemote), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(tile, 0), c(kBg), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(tile, 1), c(kBg), 0);
        p->flashTimer_ = lv_timer_create([](lv_timer_t* t) {
            auto* pg = static_cast<RemotePage*>(lv_timer_get_user_data(t));
            if (pg->flashed_) {
                const int k = int(intptr_t(lv_obj_get_user_data(pg->flashed_)));
                const bool power = !strcasecmp(pg->names_[k], "Power");
                lv_obj_set_style_bg_color(pg->flashed_, c(power ? kRemoteTint : kSurface), 0);
                lv_obj_set_style_text_color(lv_obj_get_child(pg->flashed_, 0), c(power ? kRemote : kText), 0);
                lv_obj_set_style_text_color(lv_obj_get_child(pg->flashed_, 1), c(kText2), 0);
            }
            pg->flashed_ = nullptr;
            pg->flashTimer_ = nullptr;
            lv_timer_delete(t);
        }, 220, p);
    }

    // ------------------------------------------------------------ manage (long press)

    static void onManage(lv_event_t* e) {
        auto* p = static_cast<RemotePage*>(lv_event_get_user_data(e));
        board().haptic(Haptic::Tap);
        p->managed_ = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        p->later([](RemotePage* pg) { pg->showManage(); });
    }

    void showManage() {
        stage_ = Stage::Manage;
        header(names_[managed_], cfg().name);
        lv_obj_t* col = column(46);
        lv_obj_t* relearn = pill(col, HD_ICON_RADIO, "Re-learn", 200, 40);
        lv_obj_add_event_cb(relearn, [](lv_event_t* e) {
            haptic();
            auto* p = static_cast<RemotePage*>(lv_event_get_user_data(e));
            copyStr(p->learning_, p->names_[p->managed_]);
            p->later([](RemotePage* pg) { pg->startListen(); });
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* del = pill(col, HD_ICON_TRASH_2, "Delete button", 200, 40);
        lv_obj_set_style_text_color(lv_obj_get_child(del, 0), c(kError), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(del, 1), c(kError), 0);
        lv_obj_add_event_cb(del, [](lv_event_t* e) {
            haptic();
            auto* p = static_cast<RemotePage*>(lv_event_get_user_data(e));
            IrStore::removeButton(p->cfg().id, p->names_[p->managed_]);
            app().reloadConfig();
            p->loadNames();
            toast("Button deleted", true);
            p->later([](RemotePage* pg) { pg->showGrid(); });
        }, LV_EVENT_CLICKED, this);
    }

    // ------------------------------------------------------------ pick a name

    void showPick() {
        stage_ = Stage::Pick;
        header("Learn a button", cfg().name);
        lv_obj_t* wrap = box(root_);
        lv_obj_set_pos(wrap, 0, 46);
        lv_obj_set_size(wrap, kScreenW, lv_obj_get_height(root_) - 46);
        lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_hor(wrap, 12, 0);
        lv_obj_set_style_pad_column(wrap, 6, 0);
        lv_obj_set_style_pad_row(wrap, 6, 0);
        lv_obj_set_style_pad_bottom(wrap, 8, 0);
        makeScrollable(wrap);
        for (size_t k = 0; k < sizeof(kPresets) / sizeof(kPresets[0]); ++k) {
            if (learned(kPresets[k])) continue;
            lv_obj_t* chip = pill(wrap, glyphForButton(kPresets[k]), kPresets[k], LV_SIZE_CONTENT, 34);
            lv_obj_set_style_pad_hor(chip, 12, 0);
            lv_obj_set_user_data(chip, const_cast<char*>(kPresets[k]));
            lv_obj_add_event_cb(chip, [](lv_event_t* e) {
                haptic();
                auto* p = static_cast<RemotePage*>(lv_event_get_user_data(e));
                copyStr(p->learning_, static_cast<const char*>(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
                p->later([](RemotePage* pg) { pg->startListen(); });
            }, LV_EVENT_CLICKED, this);
        }
        lv_obj_t* custom = pill(wrap, HD_ICON_PENCIL, "Other...", LV_SIZE_CONTENT, 34);
        lv_obj_set_style_pad_hor(custom, 12, 0);
        lv_obj_add_event_cb(custom, [](lv_event_t* e) {
            haptic();
            static_cast<RemotePage*>(lv_event_get_user_data(e))->later([](RemotePage* pg) { pg->showName(); });
        }, LV_EVENT_CLICKED, this);
    }

    void showName() {
        stage_ = Stage::Name;
        clearRoot();
        lv_obj_t* b = backButton(root_);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        MultiTapInput::Options o;
        o.placeholder = "Button name, e.g. Netflix";
        o.action = "Next";
        o.minLength = 1;
        o.maxLength = kIrNameLen - 1;
        o.hint = "Name the button";
        input_ = new MultiTapInput();
        input_->create(root_, 0, 48, o, [](void* ctx) {
            auto* p = static_cast<RemotePage*>(ctx);
            copyStr(p->learning_, p->input_->text());
            p->later([](RemotePage* pg) { pg->startListen(); });
        }, this);
    }

    // ------------------------------------------------------------ listen

    void startListen() {
        stage_ = Stage::Listen;
        char title[40];
        snprintf(title, sizeof(title), "Learn %s", learning_);
        header(title, nullptr);
        lv_obj_t* col = column(40);
        lv_obj_t* circle = iconCircle(col, 64, HD_ICON_RADIO, &hd_icons_32);
        lv_obj_set_style_bg_color(circle, c(kRemoteTint), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kRemote), 0);
        // Gentle pulse while listening.
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, circle);
        lv_anim_set_values(&a, LV_OPA_40, LV_OPA_COVER);
        lv_anim_set_duration(&a, 700);
        lv_anim_set_reverse_duration(&a, 700);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_style_opa(static_cast<lv_obj_t*>(o), v, 0); });
        lv_anim_start(&a);
        char msg[48];
        snprintf(msg, sizeof(msg), "Press %s on your remote", learning_);
        lv_obj_t* m = label(col, msg, fTitle(), kText);
        oneLine(m, 296);
        lv_obj_t* hint = label(col,
                               app().irPort() ? "Point it at the IR unit, close up."
                                              : "Plug the IR unit into any port,\nthen point the remote at it, close up.",
                               fCaption(), kText2);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* cancel = pill(col, HD_ICON_X, "Cancel", 110, 34);
        lv_obj_add_event_cb(cancel, onBack, LV_EVENT_CLICKED, this);
        app().learnIr();
    }

    void showNoSignal() {
        stage_ = Stage::Captured;  // reuse: Back returns to the grid
        header("Nothing received", nullptr);
        lv_obj_t* col = column(46);
        lv_obj_t* circle = iconCircle(col, 52, HD_ICON_CIRCLE_ALERT, &hd_icons_24);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kWarning), 0);
        lv_obj_t* l = label(col,
                            "Is the IR unit plugged in? Hold the remote a\nfew cm from it and press the button firmly.",
                            fCaption(), kText2);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* row = buttonRow(col);
        lv_obj_t* cancel = pill(row, HD_ICON_X, "Cancel", 110, 36);
        lv_obj_add_event_cb(cancel, onBack, LV_EVENT_CLICKED, this);
        lv_obj_t* again = accentPill(row, HD_ICON_REFRESH_CW, "Try again", 130);
        lv_obj_add_event_cb(again, [](lv_event_t* e) {
            haptic();
            static_cast<RemotePage*>(lv_event_get_user_data(e))->later([](RemotePage* pg) { pg->startListen(); });
        }, LV_EVENT_CLICKED, this);
        noSignal_ = true;
    }

    // ------------------------------------------------------------ captured: test, save

    void showCaptured() {
        stage_ = Stage::Captured;
        noSignal_ = false;
        char title[40];
        snprintf(title, sizeof(title), "Learn %s", learning_);
        header(title, nullptr);
        lv_obj_t* col = column(40);
        lv_obj_set_style_pad_row(col, 6, 0);
        lv_obj_t* circle = iconCircle(col, 48, HD_ICON_CHECK, &hd_icons_24);
        lv_obj_set_style_bg_color(circle, c(kSuccess), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kBg), 0);
        const bool known = app().irCapture().protocol != ir::Protocol::Raw;
        label(col, "Got it", fTitle(), kText);
        label(col, captured_, fCaption(), kText2);
        // Unrecognised captures are fine for many remotes, but a partial press
        // also looks like this: suggest a redo if the test does nothing.
        lv_obj_t* tip = label(col, known ? "Aim the IR unit at the device and tap Test."
                                         : "Not a standard code. If Test does nothing, tap Redo.",
                              fCaption(), known ? kMuted : kWarning);
        lv_obj_set_style_text_align(tip, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t* row = buttonRow(col);
        lv_obj_set_width(row, 310);
        lv_obj_set_style_pad_column(row, 6, 0);
        lv_obj_t* again = pill(row, HD_ICON_REFRESH_CW, "Redo", 88, 36);
        lv_obj_add_event_cb(again, [](lv_event_t* e) {
            haptic();
            static_cast<RemotePage*>(lv_event_get_user_data(e))->later([](RemotePage* pg) { pg->startListen(); });
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* test = pill(row, HD_ICON_RADIO, "Test", 92, 36);
        lv_obj_add_event_cb(test, [](lv_event_t*) {
            haptic();
            app().testIrCapture();
        }, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* save = accentPill(row, HD_ICON_CHECK, "Save", 98, kSuccess);
        lv_obj_add_event_cb(save, [](lv_event_t* e) {
            haptic();
            static_cast<RemotePage*>(lv_event_get_user_data(e))->later([](RemotePage* pg) { pg->save(); });
        }, LV_EVENT_CLICKED, this);
    }

    void save() {
        if (!IrStore::saveButton(cfg().id, learning_, app().irCapture())) {
            board().haptic(Haptic::Error);
            toast("Couldn't save (16 buttons max)", false);
            return;
        }
        board().haptic(Haptic::Success);
        app().reloadConfig();  // network task reloads the buttons it sends
        loadNames();
        char msg[48];
        snprintf(msg, sizeof(msg), "%s saved", learning_);
        toast(msg, true);
        showGrid();
    }

    static void onBack(lv_event_t* e) {
        auto* p = static_cast<RemotePage*>(lv_event_get_user_data(e));
        haptic();
        p->later([](RemotePage* pg) {
            switch (pg->stage_) {
                case Stage::Grid: back(); break;
                case Stage::Listen:
                    app().cancelIr();
                    pg->showGrid();
                    break;
                case Stage::Name: pg->showPick(); break;
                default: pg->showGrid(); break;
            }
        });
    }

    int idx_;
    lv_obj_t* root_ = nullptr;
    MultiTapInput* input_ = nullptr;
    Stage stage_ = Stage::Grid;
    char names_[kMaxIrButtons][kIrNameLen] = {};
    int count_ = 0;
    int managed_ = 0;
    char learning_[kIrNameLen] = {};
    char captured_[56] = {};
    bool noSignal_ = false;
    lv_timer_t* flashTimer_ = nullptr;
    lv_obj_t* flashed_ = nullptr;
};

}  // namespace

Page* createAddRemotePage() { return new AddRemotePage(); }
Page* createRemotePage(int index) { return new RemotePage(index); }

}  // namespace ui
}  // namespace hd
