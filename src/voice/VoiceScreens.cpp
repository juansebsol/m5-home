// Home Deck Voice screens.
//
//   Listen  big microphone button and what the last Listen heard and did.
//   Teach   name (multi-tap keypad) -> device -> action -> 8 takes, with
//           tiny-voice's checks: too quiet, a take that doesn't match the
//           others is redone, a name that sounds like another word is flagged.
//   Words   every taught word -> its page: Rename / Teach again / Delete.
#include <Arduino.h>

#include <cstdio>
#include <cstring>

#include "core/Log.h"
#include "hardware/Board.h"
#include "ui/components/MultiTapInput.h"
#include "voice/VoiceUi.h"
#include "voice/WordStore.h"

namespace hd {
namespace voice {
namespace vui {

using namespace ui::theme;
using ui::MultiTapInput;

namespace {

constexpr int kTakes = 8;  // tiny-voice: 3 / 5 / 8 takes accept the right word 83.1 / 86.0 / 88.0 % of the time
constexpr float kMinTakeConsistency = 0.55f;   // tiny-voice's redo rule
constexpr float kConfusableSimilarity = 0.85f;  // tiny-voice's "sounds like another word" rule

// "Desk lamp > off" with the chevron symbol built into LVGL's Montserrat fonts.
void actionText(char* out, size_t n, const char* device, WordAction a) {
    snprintf(out, n, "%s " LV_SYMBOL_RIGHT " %s", device, actionVerb(a));
}

const char* deviceName(const char* id) {
    const VoiceModel& m = app().model();
    const int i = m.indexOf(id);
    return i >= 0 ? m.config->devices[i].name : nullptr;
}

lv_obj_t* micButton(lv_obj_t* parent, int size, const lv_font_t* glyphFont, lv_obj_t** arcOut) {
    lv_obj_t* arc = lv_arc_create(parent);
    lv_obj_set_size(arc, size + 12, size + 12);
    lv_arc_set_rotation(arc, 270);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_range(arc, 0, 1000);
    lv_arc_set_value(arc, 0);
    lv_obj_remove_style(arc, nullptr, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, c(kSurface), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, c(kLight), LV_PART_INDICATOR);
    *arcOut = arc;

    lv_obj_t* b = box(parent);
    lv_obj_set_size(b, size, size);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, c(kRaised), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, c(kBorder), LV_STATE_PRESSED);
    lv_obj_set_style_outline_color(b, c(kLight), 0);
    lv_obj_set_style_outline_opa(b, LV_OPA_40, 0);
    lv_obj_t* g = icon(b, HD_ICON_MIC, glyphFont, kLight);
    lv_obj_center(g);
    return b;
}

// Progress ring and a glow that follows the voice level while recording.
void updateMeter(lv_obj_t* btn, lv_obj_t* arc, bool active) {
    const VoiceEngine& eng = engine();
    const bool rec = active && eng.recording();
    lv_arc_set_value(arc, rec ? eng.progress() : (active ? 1000 : 0));
    const int lvl = rec ? eng.level() : 0;  // 0..1000 of full scale; speech is usually 20..300
    const int w = lvl <= 0 ? 0 : 2 + (lvl > 250 ? 10 : lvl * 10 / 250);
    lv_obj_set_style_outline_width(btn, w, 0);
    lv_obj_set_style_bg_color(btn, c(active ? kLightTint : kRaised), 0);
}

// ================================================================ Listen

class ListenPage : public Page {
public:
    int navIndex() const override { return 0; }

    void build(lv_obj_t* root) override {
        btn_ = micButton(root, 84, &hd_icons_48, &arc_);
        lv_obj_align(arc_, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_align(btn_, LV_ALIGN_TOP_MID, 0, 6);
        lv_obj_add_event_cb(btn_, onTap, LV_EVENT_CLICKED, this);

        status_ = label(root, "", fCaption(), kText2);
        lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_CENTER, 0);
        oneLine(status_, 296);
        lv_obj_align(status_, LV_ALIGN_TOP_MID, 0, 98);

        card_ = surface(root, 296, 60, 12);
        lv_obj_align(card_, LV_ALIGN_TOP_MID, 0, 116);
        line1_ = label(card_, "", fTitle(), kText);
        oneLine(line1_, 272);
        lv_obj_align(line1_, LV_ALIGN_TOP_LEFT, 12, 9);
        line2_ = label(card_, "", fCaption(), kText2);
        oneLine(line2_, 272);
        lv_obj_align(line2_, LV_ALIGN_BOTTOM_LEFT, 12, -9);
        render();
    }

    void tick(uint32_t) override {
        updateMeter(btn_, arc_, app().busy());
        if (app().busy() != wasBusy_) render();
    }

    void onListenChanged() override { render(); }

    bool onButton(int b) override {
        if (b != 0) return false;
        start();
        return true;
    }

private:
    static void onTap(lv_event_t* e) { static_cast<ListenPage*>(lv_event_get_user_data(e))->start(); }

    void start() {
        if (app().busy()) return;
        if (app().listen()) render();
    }

    void render() {
        wasBusy_ = app().busy();
        const ListenOutcome& o = app().lastListen();
        const int n = words().count();
        if (o.stage == ListenOutcome::Stage::Recording) {
            lv_label_set_text(status_, "Listening... say a word you taught");
        } else if (o.stage == ListenOutcome::Stage::Thinking) {
            lv_label_set_text(status_, "Thinking...");
        } else if (n == 0) {
            lv_label_set_text(status_, "Teach a word first");
        } else {
            lv_label_set_text(status_, "Tap the mic (or A), then speak within 1.5 s");
        }

        char a[64], b[96];
        uint32_t color2 = kText2;
        if (o.stage == ListenOutcome::Stage::None) {
            snprintf(a, sizeof(a), "%s", n ? "Say a word you taught" : "No words yet");
            if (n) {
                snprintf(b, sizeof(b), "%d word%s taught", n, n == 1 ? "" : "s");
            } else {
                snprintf(b, sizeof(b), "Tap Teach to teach one");
            }
        } else if (o.stage != ListenOutcome::Stage::Done) {
            lv_obj_set_style_text_color(line1_, c(kMuted), 0);
            return;  // keep the previous result visible, dimmed, while listening
        } else if (!strcmp(o.decision, "mic-failed")) {
            snprintf(a, sizeof(a), "Microphone problem");
            snprintf(b, sizeof(b), "%s", o.error);
            color2 = kError;
        } else if (!o.heard) {
            snprintf(a, sizeof(a), "Didn't hear anything");
            snprintf(b, sizeof(b), "Speak a bit louder, closer to the Core2");
        } else if (!o.recognized) {
            snprintf(a, sizeof(a), "Not sure");
            if (!strcmp(o.reason, "ambiguous")) {
                snprintf(b, sizeof(b), "Closest \"%s\" %.2f, too close to another word", o.word, o.score);
            } else {
                snprintf(b, sizeof(b), "Closest \"%s\" %.2f, needs %.2f", o.word, o.score, words().threshold());
            }
        } else {
            actionText(a, sizeof(a), o.device, o.action);
            switch (o.cmd) {
                case ListenOutcome::Cmd::Sending:
                    snprintf(b, sizeof(b), "Heard \"%s\" %.2f \xE2\x80\xA2 sending...", o.word, o.score);
                    break;
                case ListenOutcome::Cmd::Confirmed:
                    snprintf(b, sizeof(b), "Heard \"%s\" %.2f \xE2\x80\xA2 done in %u ms", o.word, o.score,
                             unsigned(o.rttMs));
                    color2 = kSuccess;
                    break;
                case ListenOutcome::Cmd::NoAnswer:
                    snprintf(b, sizeof(b), "Heard \"%s\" \xE2\x80\xA2 the device didn't answer", o.word);
                    color2 = kError;
                    break;
                default:
                    snprintf(b, sizeof(b), "%s", o.error[0] ? o.error : "Not sent");
                    color2 = kError;
                    break;
            }
        }
        lv_obj_set_style_text_color(line1_, c(kText), 0);
        lv_label_set_text(line1_, a);
        lv_label_set_text(line2_, b);
        lv_obj_set_style_text_color(line2_, c(color2), 0);
    }

    lv_obj_t* btn_ = nullptr;
    lv_obj_t* arc_ = nullptr;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* card_ = nullptr;
    lv_obj_t* line1_ = nullptr;
    lv_obj_t* line2_ = nullptr;
    bool wasBusy_ = false;
};

// ================================================================ Teach

class TeachPage : public Page {
public:
    explicit TeachPage(int wordIndex) : again_(wordIndex) {}
    ~TeachPage() override { delete input_; }
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        root_ = root;
        if (again_ >= 0 && again_ < words().count()) {
            const Word& w = words().at(again_);
            copyStr(id_, w.id);
            copyStr(name_, w.name);
            copyStr(deviceId_, w.deviceId);
            action_ = w.action;
            showTakes();
        } else {
            again_ = -1;
            showName();
        }
    }

    void onVoice(const VoiceEvent& e) override {
        if (stage_ != Stage::Takes || e.capture != Capture::Take) return;
        if (e.kind == VoiceEvent::Kind::Recorded) {
            setStatus("Thinking...", kText2);
            return;
        }
        if (e.kind == VoiceEvent::Kind::Failed) {
            setStatus("The microphone didn't start - try again", kError);
            return;
        }
        if (e.peak < kQuietPeak) {
            board().haptic(Haptic::Error);
            setStatus("Too quiet - say it a bit louder, then tap again", kWarning);
            return;
        }
        memcpy(takes_ + k_ * kDim, e.embedding, sizeof(float) * kDim);
        ++k_;
        HD_LOG("TEACH", "\"%s\" take %d of %d: peak %.3f, encoder %.1f ms", name_, k_, kTakes, e.peak,
               e.timing.encoderUs / 1000.0f);
        if (k_ < kTakes) {
            refreshDots();
            setStatus("Good. Tap again for the next take", kText2);
            return;
        }
        // All takes in: re-record one that doesn't sound like the others.
        float consistency[kTakes];
        tv::takeConsistency(takes_, kTakes, consistency);
        int worst = 0;
        for (int i = 1; i < kTakes; ++i) {
            if (consistency[i] < consistency[worst]) worst = i;
        }
        char line[96];
        int w = snprintf(line, sizeof(line), "\"%s\" take consistency", name_);
        for (int i = 0; i < kTakes && w < int(sizeof(line)) - 6; ++i) w += snprintf(line + w, sizeof(line) - w, " %.2f", consistency[i]);
        HD_LOG("TEACH", "%s", line);
        if (consistency[worst] < kMinTakeConsistency) {
            // Move the last take into the odd one's place and record a new last take.
            memcpy(takes_ + worst * kDim, takes_ + (kTakes - 1) * kDim, sizeof(float) * kDim);
            k_ = kTakes - 1;
            refreshDots();
            snprintf(line, sizeof(line), "Take %d didn't sound like the others (%.2f). Say it again", worst + 1,
                     consistency[worst]);
            board().haptic(Haptic::Error);
            setStatus(line, kWarning);
            return;
        }
        tv::buildPrototype(takes_, kTakes, prototype_);
        float sim = 0;
        const int close = words().closest(prototype_, sim, id_[0] ? id_ : nullptr);
        if (close >= 0 && sim >= kConfusableSimilarity) {
            showSimilar(close, sim);
        } else {
            save();
        }
    }

    void tick(uint32_t) override {
        if (stage_ == Stage::Takes && btn_) updateMeter(btn_, arc_, app().busy());
    }

    bool onButton(int b) override {
        if (b == 0) {
            if (!app().busy()) stepBack();
            return true;
        }
        if (b == 1 && stage_ == Stage::Takes) {
            record();
            return true;
        }
        return false;
    }

private:
    enum class Stage : uint8_t { Name, Device, Action, Takes, Similar, Saved };

    void clearRoot() {
        delete input_;  // before its widgets go
        input_ = nullptr;
        btn_ = arc_ = status_ = nullptr;
        lv_obj_clean(root_);
    }

    static void onBack(lv_event_t* e) {
        auto* p = static_cast<TeachPage*>(lv_event_get_user_data(e));
        haptic();
        if (!app().busy()) lv_async_call([](void* u) { static_cast<TeachPage*>(u)->stepBack(); }, p);
    }

    void stepBack() {
        switch (stage_) {
            case Stage::Device: showName(); break;
            case Stage::Action: showDevices(); break;
            case Stage::Takes:
            case Stage::Similar:
                if (k_ > 0) toast("Takes discarded", false);
                if (again_ >= 0) {
                    back();
                } else {
                    showAction();
                }
                break;
            default: back(); break;
        }
    }

    // ------------------------------------------------------------ 1. name

    void showName() {
        stage_ = Stage::Name;
        clearRoot();
        lv_obj_t* b = backButton(root_);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, this);
        MultiTapInput::Options o;
        o.placeholder = "Name, e.g. Lamp off";
        o.action = "Next";
        o.minLength = 1;
        o.maxLength = kWordNameLen - 1;
        o.hint = "Step 1 of 3: name the word";
        input_ = new MultiTapInput();
        input_->create(root_, 0, 48, o, onNameDone, this);
        if (name_[0]) input_->setText(name_);
    }

    static void onNameDone(void* ctx) {
        auto* p = static_cast<TeachPage*>(ctx);
        if (words().list().nameTaken(p->input_->text())) {
            toast("Another word already has this name", false);
            return;
        }
        copyStr(p->name_, p->input_->text());
        lv_async_call([](void* u) { static_cast<TeachPage*>(u)->showDevices(); }, p);
    }

    // ------------------------------------------------------------ 2. device

    void showDevices() {
        stage_ = Stage::Device;
        clearRoot();
        header(root_, "Step 2 of 3: which device?", onBack, this);
        lv_obj_t* col = column(root_, 44);
        const VoiceModel& m = app().model();
        int shown = 0;
        for (int i = 0; i < m.config->deviceCount; ++i) {
            if (!m.switchable(i)) continue;
            const DeviceConfig& d = m.config->devices[i];
            lv_obj_t* row = surface(col, 296, 50, 12);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            if (!strcmp(d.id, deviceId_)) lv_obj_set_style_bg_color(row, c(kRaised), 0);
            lv_obj_t* ic = icon(row, glyphFor(d.type), &hd_icons_20, accentFor(d.type));
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
            lv_obj_t* name = label(row, d.name, fBody(), kText);
            oneLine(name, 200);
            lv_obj_align(name, LV_ALIGN_TOP_LEFT, 44, 7);
            char st[40];
            uint32_t color;
            deviceStatus(i, st, sizeof(st), color);
            char sub[64];
            snprintf(sub, sizeof(sub), "%s \xE2\x80\xA2 %s", d.driver == DriverType::Shelly ? "Shelly" : "Tuya", st);
            lv_obj_t* s = label(row, sub, fCaption(), color);
            oneLine(s, 220);
            lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 44, -7);
            lv_obj_t* ch = icon(row, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
            lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -10, 0);
            lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(row, onDevice, LV_EVENT_CLICKED, this);
            ++shown;
        }
        if (!shown) {
            lv_obj_t* l = label(col, "No Shelly or Tuya devices saved.\nAdd them in Home Deck first; this build\nuses the devices Home Deck saved.",
                                fCaption(), kText2);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_margin_top(l, 30, 0);
        }
    }

    static void onDevice(lv_event_t* e) {
        auto* p = static_cast<TeachPage*>(lv_event_get_user_data(e));
        const int i = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        haptic();
        copyStr(p->deviceId_, app().model().config->devices[i].id);
        lv_async_call([](void* u) { static_cast<TeachPage*>(u)->showAction(); }, p);
    }

    // ------------------------------------------------------------ 3. action

    void showAction() {
        stage_ = Stage::Action;
        clearRoot();
        header(root_, "Step 3 of 3: what should it do?", onBack, this);
        lv_obj_t* col = column(root_, 44);
        const char* dev = deviceName(deviceId_);
        static const struct {
            WordAction a;
            const char* glyph;
            const char* title;
            const char* sub;
        } kRows[] = {
            {WordAction::Toggle, HD_ICON_ARROW_LEFT_RIGHT, "Toggle", "On if it's off, off if it's on"},
            {WordAction::On, HD_ICON_POWER, "Turn on", nullptr},
            {WordAction::Off, HD_ICON_POWER, "Turn off", nullptr},
        };
        for (const auto& r : kRows) {
            lv_obj_t* row = surface(col, 296, 46, 12);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            if (visitedAction_ && r.a == action_) lv_obj_set_style_bg_color(row, c(kRaised), 0);
            lv_obj_t* ic = icon(row, r.glyph, &hd_icons_20, r.a == WordAction::Off ? kText2 : kLight);
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
            char title[48];
            snprintf(title, sizeof(title), "%s %s", r.title, dev ? dev : "");
            lv_obj_t* t = label(row, title, fBody(), kText);
            oneLine(t, 230);
            if (r.sub) {
                lv_obj_align(t, LV_ALIGN_TOP_LEFT, 44, 5);
                lv_obj_t* s = label(row, r.sub, fCaption(), kMuted);
                lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 44, -5);
            } else {
                lv_obj_align(t, LV_ALIGN_LEFT_MID, 44, 0);
            }
            lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(r.a)));
            lv_obj_add_event_cb(row, onAction, LV_EVENT_CLICKED, this);
        }
        visitedAction_ = true;
    }

    static void onAction(lv_event_t* e) {
        auto* p = static_cast<TeachPage*>(lv_event_get_user_data(e));
        haptic();
        p->action_ = WordAction(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        lv_async_call([](void* u) { static_cast<TeachPage*>(u)->showTakes(); }, p);
    }

    // ------------------------------------------------------------ 4. takes

    void showTakes() {
        stage_ = Stage::Takes;
        k_ = 0;
        clearRoot();
        char title[48];
        snprintf(title, sizeof(title), "Say \"%s\"", name_);
        header(root_, title, onBack, this);
        char sub[64];
        const char* dev = deviceName(deviceId_);
        actionText(sub, sizeof(sub), dev ? dev : "(device removed)", action_);
        lv_obj_t* s = label(root_, sub, fCaption(), kText2);
        oneLine(s, 272);
        lv_obj_align(s, LV_ALIGN_TOP_LEFT, 48, 36);

        dots_ = box(root_);
        lv_obj_set_size(dots_, kTakes * 18, 12);
        lv_obj_align(dots_, LV_ALIGN_TOP_MID, 0, 60);
        lv_obj_set_flex_flow(dots_, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(dots_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(dots_, 8, 0);
        for (int i = 0; i < kTakes; ++i) {
            lv_obj_t* d = box(dots_);
            lv_obj_set_size(d, 10, 10);
            lv_obj_set_style_radius(d, 5, 0);
            lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(d, 1, 0);
        }

        btn_ = micButton(root_, 72, &hd_icons_32, &arc_);
        lv_obj_align(arc_, LV_ALIGN_TOP_MID, 0, 80);
        lv_obj_align(btn_, LV_ALIGN_TOP_MID, 0, 86);
        lv_obj_add_event_cb(btn_, onRecord, LV_EVENT_CLICKED, this);

        status_ = label(root_, "", fCaption(), kText2);
        lv_label_set_long_mode(status_, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(status_, 296);
        lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(status_, LV_ALIGN_TOP_MID, 0, 172);
        refreshDots();
        setStatus("Tap the mic (or B), then say it within 1.5 s", kText2);
    }

    static void onRecord(lv_event_t* e) { static_cast<TeachPage*>(lv_event_get_user_data(e))->record(); }

    void record() {
        if (stage_ != Stage::Takes || app().busy()) return;
        haptic();
        if (!app().recordTake()) return;
        char line[48];
        snprintf(line, sizeof(line), "Listening... take %d of %d", k_ + 1, kTakes);
        setStatus(line, kLight);
    }

    void refreshDots() {
        for (int i = 0; i < kTakes; ++i) {
            lv_obj_t* d = lv_obj_get_child(dots_, i);
            const bool done = i < k_;
            lv_obj_set_style_bg_color(d, c(done ? kLight : kSurface), 0);
            lv_obj_set_style_border_color(d, c(done ? kLight : (i == k_ ? kText2 : kBorder)), 0);
        }
    }

    void setStatus(const char* text, uint32_t color) {
        if (!status_) return;
        lv_label_set_text(status_, text);
        lv_obj_set_style_text_color(status_, c(color), 0);
    }

    // ------------------------------------------------------------ 5. checks + save

    void showSimilar(int other, float sim) {
        stage_ = Stage::Similar;
        clearRoot();
        header(root_, "Sounds like another word", onBack, this);
        lv_obj_t* col = column(root_, 48);
        char line[192];
        snprintf(line, sizeof(line), "\"%s\" sounds like \"%s\" (similarity %.2f).\nThey may get mixed up: Listen will often\nanswer \"Not sure\". A more different word works better.",
                 name_, words().at(other).name, sim);
        lv_obj_t* l = label(col, line, fCaption(), kText2);
        lv_obj_set_width(l, 288);
        lv_obj_set_style_text_line_space(l, 3, 0);
        lv_obj_t* row = box(col);
        lv_obj_set_size(row, 296, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_t* keep = pill(row, HD_ICON_CHECK, "Save anyway", 144, 36);
        lv_obj_add_event_cb(keep, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) { static_cast<TeachPage*>(u)->save(); }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
        lv_obj_t* redo = pill(row, HD_ICON_ROTATE_CW, "Start over", 144, 36);
        lv_obj_add_event_cb(redo, [](lv_event_t* e) {
            haptic();
            lv_async_call([](void* u) { static_cast<TeachPage*>(u)->showTakes(); }, lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, this);
        HD_LOG("TEACH", "\"%s\" is close to \"%s\" (%.2f)", name_, words().at(other).name, sim);
    }

    void save() {
        Word w;
        WordList& list = words().edit();
        if (id_[0]) {
            copyStr(w.id, id_);
        } else {
            list.allocateId(w.id, sizeof(w.id));
        }
        copyStr(w.name, name_);
        copyStr(w.deviceId, deviceId_);
        w.action = action_;
        w.takes = kTakes;
        memcpy(w.prototype, prototype_, sizeof(prototype_));
        if (list.put(w) < 0) {
            toast("64 words is the limit - delete one first", false);
            return;
        }
        if (!words().save()) toast("Couldn't save to flash", false);
        copyStr(id_, w.id);
        HD_LOG("TEACH", "Saved \"%s\" as %s: %s %s (%d words)", name_, w.id, deviceName(deviceId_) ? deviceName(deviceId_) : deviceId_,
               actionVerb(action_), words().count());
        showSaved();
    }

    void showSaved() {
        stage_ = Stage::Saved;
        clearRoot();
        lv_obj_t* col = box(root_);
        lv_obj_set_size(col, kScreenW, lv_obj_get_height(root_));
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 6, 0);
        lv_obj_t* circle = iconCircle(col, 56, HD_ICON_CHECK, &hd_icons_32);
        lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kSuccess), 0);
        char line[64];
        snprintf(line, sizeof(line), "Saved \"%s\"", name_);
        label(col, line, fTitle(), kText);
        char act[64];
        const char* dev = deviceName(deviceId_);
        actionText(act, sizeof(act), dev ? dev : deviceId_, action_);
        label(col, act, fCaption(), kText2);
        lv_obj_t* row = box(col);
        lv_obj_set_size(row, 296, 40);
        lv_obj_set_style_margin_top(row, 8, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_t* listen = pill(row, HD_ICON_MIC, "Try it", 120, 36);
        lv_obj_add_event_cb(listen, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { goTab(0); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* another = pill(row, HD_ICON_PLUS, "Teach another", 144, 36);
        lv_obj_add_event_cb(another, [](lv_event_t*) {
            haptic();
            lv_async_call([](void*) { replace(PageId::Teach, -1); }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);
        board().haptic(Haptic::Success);
    }

    lv_obj_t* root_ = nullptr;
    MultiTapInput* input_ = nullptr;
    lv_obj_t* dots_ = nullptr;
    lv_obj_t* btn_ = nullptr;
    lv_obj_t* arc_ = nullptr;
    lv_obj_t* status_ = nullptr;
    Stage stage_ = Stage::Name;
    int again_ = -1;  // teaching an existing word again: its index
    bool visitedAction_ = false;
    char id_[kWordIdLen] = {};
    char name_[kWordNameLen] = {};
    char deviceId_[kIdLen] = {};
    WordAction action_ = WordAction::Toggle;
    int k_ = 0;
    float takes_[kTakes * kDim] = {};
    float prototype_[kDim] = {};
};

// ================================================================ Words

class WordsPage : public Page {
public:
    int navIndex() const override { return 2; }

    void build(lv_obj_t* root) override {
        const int n = words().count();
        lv_obj_t* bar = header(root, "Words");
        if (n) {
            char count[24];
            snprintf(count, sizeof(count), "%d of %d", n, kMaxWords);
            lv_obj_t* l = label(bar, count, fCaption(), kMuted);
            lv_obj_align(l, LV_ALIGN_RIGHT_MID, -kPad, 0);
        }
        if (!n) {
            lv_obj_t* col = box(root);
            lv_obj_set_size(col, kScreenW, lv_obj_get_height(root) - 40);
            lv_obj_set_pos(col, 0, 30);
            lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(col, 6, 0);
            lv_obj_t* circle = iconCircle(col, 56, HD_ICON_AUDIO_LINES, &hd_icons_32);
            lv_obj_set_style_text_color(lv_obj_get_child(circle, 0), c(kLight), 0);
            label(col, "No words yet", fTitle(), kText);
            lv_obj_t* hint = label(col, "Tap Teach: type a name, pick a device,\nthen say the word 8 times.", fCaption(), kText2);
            lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
            return;
        }
        lv_obj_t* col = column(root, 44);
        for (int i = 0; i < n; ++i) {
            const Word& w = words().at(i);
            lv_obj_t* row = surface(col, 296, 50, 12);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t* ic = icon(row, HD_ICON_MIC, &hd_icons_20, kLight);
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
            lv_obj_t* name = label(row, w.name, fBody(), kText);
            oneLine(name, 220);
            lv_obj_align(name, LV_ALIGN_TOP_LEFT, 44, 7);
            char sub[64];
            const char* dev = deviceName(w.deviceId);
            if (dev) {
                actionText(sub, sizeof(sub), dev, w.action);
            } else {
                snprintf(sub, sizeof(sub), "Its device is no longer in Home Deck");
            }
            lv_obj_t* s = label(row, sub, fCaption(), dev ? kText2 : kWarning);
            oneLine(s, 220);
            lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 44, -7);
            lv_obj_t* ch = icon(row, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
            lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -10, 0);
            lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(
                row,
                [](lv_event_t* e) {
                    haptic();
                    const int i = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
                    lv_async_call([](void* u) { navigate(PageId::Word, int(intptr_t(u))); }, reinterpret_cast<void*>(intptr_t(i)));
                },
                LV_EVENT_CLICKED, nullptr);
        }
    }
};

// ================================================================ one word

class WordPage : public Page {
public:
    explicit WordPage(int i) : idx_(i) {}
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        if (idx_ < 0 || idx_ >= words().count()) {
            label(root, "This word was deleted", fBody(), kText2);
            return;
        }
        const Word& w = words().at(idx_);
        header(root, w.name, [](lv_event_t*) { haptic(); lv_async_call([](void*) { back(); }, nullptr); });
        lv_obj_t* col = column(root, 46);

        lv_obj_t* card = surface(col, 296, 72, 12);
        char line[64];
        const char* dev = deviceName(w.deviceId);
        if (dev) {
            actionText(line, sizeof(line), dev, w.action);
        } else {
            snprintf(line, sizeof(line), "Device no longer in Home Deck");
        }
        lv_obj_t* l1 = label(card, line, fBody(), dev ? kText : kWarning);
        oneLine(l1, 272);
        lv_obj_align(l1, LV_ALIGN_TOP_LEFT, 12, 8);
        status_ = label(card, "", fCaption(), kText2);
        oneLine(status_, 272);
        lv_obj_align(status_, LV_ALIGN_LEFT_MID, 12, 4);
        snprintf(line, sizeof(line), "%s \xE2\x80\xA2 fingerprint from %u takes", w.id, w.takes);
        lv_obj_t* l3 = label(card, line, fCaption(), kMuted);
        lv_obj_align(l3, LV_ALIGN_BOTTOM_LEFT, 12, -8);
        if (dev) onState(app().model().indexOf(w.deviceId));

        lv_obj_t* row = box(col);
        lv_obj_set_size(row, 296, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 6, 0);
        lv_obj_t* rename = pill(row, HD_ICON_PENCIL, "Rename", 94, 36);
        lv_obj_add_event_cb(rename, onRename, LV_EVENT_CLICKED, this);
        lv_obj_t* again = pill(row, HD_ICON_MIC, "Teach again", 124, 36);
        lv_obj_add_event_cb(again, onAgain, LV_EVENT_CLICKED, this);
        del_ = pill(row, HD_ICON_TRASH_2, nullptr, 66, 36);
        lv_obj_add_event_cb(del_, onDelete, LV_EVENT_CLICKED, this);
    }

    void onState(int i) override {
        if (!status_ || i < 0 || idx_ >= words().count()) return;
        if (strcmp(app().model().config->devices[i].id, words().at(idx_).deviceId) != 0) return;
        char st[40];
        uint32_t color;
        deviceStatus(i, st, sizeof(st), color);
        char line[56];
        snprintf(line, sizeof(line), "Device now: %s", st);
        lv_label_set_text(status_, line);
        lv_obj_set_style_text_color(status_, c(color), 0);
    }

    void tick(uint32_t now) override {
        if (armedUntil_ && int32_t(now - armedUntil_) >= 0) {
            armedUntil_ = 0;
            lv_obj_set_style_bg_color(del_, c(kRaised), 0);
            lv_label_set_text(lv_obj_get_child(del_, 1), "");
        }
    }

private:
    static void onRename(lv_event_t* e) {
        haptic();
        lv_async_call([](void* u) { navigate(PageId::Rename, static_cast<WordPage*>(u)->idx_); }, lv_event_get_user_data(e));
    }

    static void onAgain(lv_event_t* e) {
        haptic();
        lv_async_call([](void* u) { navigate(PageId::Teach, static_cast<WordPage*>(u)->idx_); }, lv_event_get_user_data(e));
    }

    static void onDelete(lv_event_t* e) {
        auto* p = static_cast<WordPage*>(lv_event_get_user_data(e));
        haptic();
        if (!p->armedUntil_) {  // first tap arms, second tap (within 3 s) deletes
            p->armedUntil_ = millis() + 3000;
            lv_obj_set_style_bg_color(p->del_, c(kError), 0);
            if (lv_obj_get_child_count(p->del_) < 2) label(p->del_, "", fCaption(), kText);
            lv_label_set_text(lv_obj_get_child(p->del_, 1), "Sure?");
            return;
        }
        lv_async_call([](void* u) { static_cast<WordPage*>(u)->remove(); }, p);
    }

    void remove() {
        char id[kWordIdLen], name[kWordNameLen];
        copyStr(id, words().at(idx_).id);
        copyStr(name, words().at(idx_).name);
        words().edit().remove(id);
        words().save();
        HD_LOG("VOICE", "Deleted \"%s\" (%s)", name, id);
        toast("Word deleted", true);
        back();
    }

    int idx_;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* del_ = nullptr;
    uint32_t armedUntil_ = 0;
};

// ================================================================ rename

class RenamePage : public Page {
public:
    explicit RenamePage(int i) : idx_(i) {}
    ~RenamePage() override { delete input_; }
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        lv_obj_t* b = backButton(root);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, [](lv_event_t*) { haptic(); lv_async_call([](void*) { back(); }, nullptr); },
                            LV_EVENT_CLICKED, nullptr);
        MultiTapInput::Options o;
        o.placeholder = "New name";
        o.action = "Save";
        o.minLength = 1;
        o.maxLength = kWordNameLen - 1;
        o.hint = "Only the label changes: the sound stays";
        input_ = new MultiTapInput();
        input_->create(root, 0, 48, o, onDone, this);
        if (idx_ >= 0 && idx_ < words().count()) input_->setText(words().at(idx_).name);
    }

private:
    static void onDone(void* ctx) {
        auto* p = static_cast<RenamePage*>(ctx);
        if (p->idx_ < 0 || p->idx_ >= words().count()) return;
        Word& w = words().edit().words[p->idx_];
        if (words().list().nameTaken(p->input_->text(), w.id)) {
            toast("Another word already has this name", false);
            return;
        }
        HD_LOG("VOICE", "Renamed \"%s\" (%s) to \"%s\"", w.name, w.id, p->input_->text());
        copyStr(w.name, p->input_->text());
        words().save();
        lv_async_call([](void*) { back(); }, nullptr);
    }

    int idx_;
    MultiTapInput* input_ = nullptr;
};

}  // namespace

Page* createPage(PageId id, int arg) {
    switch (id) {
        case PageId::Teach: return new TeachPage(arg);
        case PageId::Words: return new WordsPage();
        case PageId::Word: return new WordPage(arg);
        case PageId::Rename: return new RenamePage(arg);
        default: return new ListenPage();
    }
}

}  // namespace vui
}  // namespace voice
}  // namespace hd
