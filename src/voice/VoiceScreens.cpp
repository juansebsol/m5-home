// Home Deck Voice screens (voice build only), as Home Deck pages.
//
//   Listen          from the mic button on Home: big microphone, what was heard and done.
//   Voice           Settings > Voice: Listen, every taught word, Teach a word.
//   Word            Rename / Teach again / Delete.
//   Teach           name (multi-tap keypad) -> device -> action -> 8 takes, with
//                   tiny-voice's checks: too quiet, a take that doesn't match the
//                   others is redone, a word that sounds like another is flagged.
//   Rename          the keypad, pre-filled.
// The Core2's middle button [B] listens / records a take on these screens.
#include <Arduino.h>

#include <cstdio>
#include <cstring>

#include "core/Log.h"
#include "hardware/Board.h"
#include "ui/Ui.h"
#include "ui/UiInternal.h"
#include "ui/components/MultiTapInput.h"
#include "voice/VoiceService.h"
#include "voice/WordStore.h"

namespace hd {
namespace ui {

using namespace theme;
using voice::Capture;
using voice::kDim;
using voice::kMaxWords;
using voice::kWordIdLen;
using voice::kWordNameLen;
using voice::ListenOutcome;
using voice::TakeResult;
using voice::Word;
using voice::WordAction;
using voice::WordList;
using voice::service;
using voice::words;

namespace {

constexpr int kTakes = 8;  // tiny-voice: 3 / 5 / 8 takes accept the right word 83.1 / 86.0 / 88.0 % of the time
constexpr float kMinTakeConsistency = 0.55f;    // tiny-voice's redo rule
constexpr float kConfusableSimilarity = 0.85f;  // tiny-voice's "sounds like another word" rule
bool gListenShowing = false;

// Devices a word can switch: Shelly or Tuya, with on/off.
bool switchable(int i) {
    const UiModel& m = model();
    const DeviceConfig& d = m.config->devices[i];
    return (d.driver == DriverType::TuyaLAN || d.driver == DriverType::Shelly) && (m.caps[i] & cap::Power);
}

const char* deviceName(const char* id) {
    const int i = model().indexOf(id);
    return i >= 0 ? model().config->devices[i].name : nullptr;
}

// "Desk lamp > off" with the chevron symbol built into LVGL's Montserrat fonts.
void actionText(char* out, size_t n, const char* device, WordAction a) {
    snprintf(out, n, "%s " LV_SYMBOL_RIGHT " %s", device, voice::actionVerb(a));
}

lv_obj_t* header(lv_obj_t* root, const char* title, lv_event_cb_t onBack, void* ctx) {
    lv_obj_t* bar = box(root);
    lv_obj_set_size(bar, kScreenW, 44);
    lv_obj_t* b = backButton(bar);
    lv_obj_align(b, LV_ALIGN_LEFT_MID, 4, 0);
    lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, ctx);
    lv_obj_t* t = label(bar, title, fTitle(), kText);
    oneLine(t, 200);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 48, 0);
    return bar;
}

void backAsync(lv_event_t*) {
    haptic();
    lv_async_call([](void*) { back(); }, nullptr);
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

// Two-line list row: icon, title, subtitle, chevron.
lv_obj_t* row(lv_obj_t* parent, const char* glyph, uint32_t tint, const char* title, const char* sub,
              uint32_t subColor) {
    lv_obj_t* r = surface(parent, 296, sub ? 50 : 42, 12);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* ic = icon(r, glyph, &hd_icons_20, tint);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_t* t = label(r, title, fBody(), kText);
    oneLine(t, 220);
    if (sub) {
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, 44, 7);
        lv_obj_t* s = label(r, sub, fCaption(), subColor);
        oneLine(s, 220);
        lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 44, -7);
    } else {
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 44, 0);
    }
    lv_obj_t* ch = icon(r, HD_ICON_CHEVRON_RIGHT, &hd_icons_16, kMuted);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -10, 0);
    return r;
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
void updateMeter(lv_obj_t* btn, lv_obj_t* arc) {
    const voice::VoiceEngine& eng = voice::engine();
    const bool active = service().busy();
    const bool rec = active && eng.recording();
    lv_arc_set_value(arc, rec ? eng.progress() : (active ? 1000 : 0));
    const int lvl = rec ? eng.level() : 0;  // 0..1000 of full scale; speech is usually 20..300
    const int w = lvl <= 0 ? 0 : 2 + (lvl > 250 ? 10 : lvl * 10 / 250);
    lv_obj_set_style_outline_width(btn, w, 0);
    lv_obj_set_style_bg_color(btn, c(active ? kLightTint : kRaised), 0);
}

// Voice pages refresh their meter at 25 Hz (Home Deck ticks pages every 200 ms).
class MeterPage : public Page {
public:
    ~MeterPage() override {
        if (timer_) lv_timer_delete(timer_);
    }

protected:
    void startMeter() {
        timer_ = lv_timer_create([](lv_timer_t* t) { static_cast<MeterPage*>(lv_timer_get_user_data(t))->meter(); },
                                 40, this);
    }
    virtual void meter() {}
    lv_timer_t* timer_ = nullptr;
};

// ================================================================ Listen

class ListenPage : public MeterPage {
public:
    explicit ListenPage(bool startNow) : startNow_(startNow) { gListenShowing = true; }
    ~ListenPage() override { gListenShowing = false; }
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        lv_obj_t* bar = header(root, "Listen", backAsync, nullptr);
        lv_obj_t* wordsBtn = pill(bar, HD_ICON_AUDIO_LINES, "Words", 92, 30);
        lv_obj_align(wordsBtn, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_add_event_cb(
            wordsBtn,
            [](lv_event_t*) {
                haptic();
                lv_async_call([](void*) { navigate(PageId::Voice); }, nullptr);
            },
            LV_EVENT_CLICKED, nullptr);

        btn_ = micButton(root, 84, &hd_icons_48, &arc_);
        lv_obj_align(arc_, LV_ALIGN_TOP_MID, 0, 42);
        lv_obj_align(btn_, LV_ALIGN_TOP_MID, 0, 48);
        lv_obj_add_event_cb(btn_, onTap, LV_EVENT_CLICKED, this);

        status_ = label(root, "", fCaption(), kText2);
        lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_CENTER, 0);
        oneLine(status_, 296);
        lv_obj_align(status_, LV_ALIGN_TOP_MID, 0, 144);

        lv_obj_t* card = surface(root, 296, 54, 12);
        lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 162);
        line1_ = label(card, "", fTitle(), kText);
        oneLine(line1_, 272);
        lv_obj_align(line1_, LV_ALIGN_TOP_LEFT, 12, 7);
        line2_ = label(card, "", fCaption(), kText2);
        oneLine(line2_, 272);
        lv_obj_align(line2_, LV_ALIGN_BOTTOM_LEFT, 12, -7);
        render();
        startMeter();
        if (startNow_) lv_async_call([](void* u) { static_cast<ListenPage*>(u)->start(); }, this);
    }

    void onEvent(const AppEvent& e) override {
        if (e.kind == EventKind::Voice && Capture(e.index) == Capture::Listen) render();
    }

    bool onButton(int b) override {
        if (b != 1) return false;
        start();
        return true;
    }

private:
    void meter() override { updateMeter(btn_, arc_); }

    static void onTap(lv_event_t* e) {
        haptic();
        static_cast<ListenPage*>(lv_event_get_user_data(e))->start();
    }

    void start() {
        if (!service().busy()) service().listen();
    }

    void render() {
        const ListenOutcome& o = service().lastListen();
        const int n = words().count();
        if (o.stage == ListenOutcome::Stage::Recording) {
            lv_label_set_text(status_, "Listening... say a word you taught");
        } else if (o.stage == ListenOutcome::Stage::Thinking) {
            lv_label_set_text(status_, "Thinking...");
        } else if (n == 0) {
            lv_label_set_text(status_, "Teach a word first: tap Words");
        } else {
            lv_label_set_text(status_, "Tap the mic (or B), then speak within 1.5 s");
        }

        char a[64], b[96];
        uint32_t color2 = kText2;
        if (o.stage == ListenOutcome::Stage::None) {
            snprintf(a, sizeof(a), "%s", n ? "Say a word you taught" : "No words yet");
            if (n) {
                snprintf(b, sizeof(b), "%d word%s taught", n, n == 1 ? "" : "s");
            } else {
                snprintf(b, sizeof(b), "Words > Teach a word");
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

    bool startNow_;
    lv_obj_t* btn_ = nullptr;
    lv_obj_t* arc_ = nullptr;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* line1_ = nullptr;
    lv_obj_t* line2_ = nullptr;
};

// ================================================================ Settings > Voice

class VoicePage : public Page {
public:
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        lv_obj_t* bar = header(root, "Voice", backAsync, nullptr);
        const int n = words().count();
        char count[24];
        snprintf(count, sizeof(count), "%d of %d words", n, kMaxWords);
        lv_obj_t* l = label(bar, count, fCaption(), kMuted);
        lv_obj_align(l, LV_ALIGN_RIGHT_MID, -kPad, 0);

        lv_obj_t* col = column(root, 46);
        lv_obj_t* listen = row(col, HD_ICON_MIC, kLight, "Listen", "Say a word, its device switches", kMuted);
        lv_obj_add_event_cb(
            listen,
            [](lv_event_t*) {
                haptic();
                lv_async_call([](void*) { navigate(PageId::VoiceListen, 1); }, nullptr);
            },
            LV_EVENT_CLICKED, nullptr);

        for (int i = 0; i < n; ++i) {
            const Word& w = words().at(i);
            char sub[64];
            const char* dev = deviceName(w.deviceId);
            if (dev) {
                actionText(sub, sizeof(sub), dev, w.action);
            } else {
                snprintf(sub, sizeof(sub), "Its device is no longer in Home Deck");
            }
            lv_obj_t* r = row(col, HD_ICON_AUDIO_LINES, kText2, w.name, sub, dev ? kText2 : kWarning);
            lv_obj_set_user_data(r, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(
                r,
                [](lv_event_t* e) {
                    haptic();
                    void* i = lv_obj_get_user_data(lv_event_get_current_target_obj(e));
                    lv_async_call([](void* u) { navigate(PageId::VoiceWord, int(intptr_t(u))); }, i);
                },
                LV_EVENT_CLICKED, nullptr);
        }

        lv_obj_t* teach = row(col, HD_ICON_PLUS, kSuccess, "Teach a word", nullptr, 0);
        lv_obj_add_event_cb(
            teach,
            [](lv_event_t*) {
                haptic();
                lv_async_call([](void*) { navigate(PageId::VoiceTeach, -1); }, nullptr);
            },
            LV_EVENT_CLICKED, nullptr);

        char foot[128];
        snprintf(foot, sizeof(foot),
                 "Teach: name it, pick a device, say it 8 times.\nListen needs %.2f similarity and a %.2f lead.\nAudio is never stored.",
                 words().threshold(), words().margin());
        lv_obj_t* f = label(col, foot, fCaption(), kMuted);
        lv_obj_set_width(f, 288);
        lv_obj_set_style_text_line_space(f, 2, 0);
    }
};

// ================================================================ one word

class WordPage : public Page {
public:
    explicit WordPage(int i) : idx_(i) {}
    bool isRoot() const override { return false; }

    void build(lv_obj_t* root) override {
        if (idx_ < 0 || idx_ >= words().count()) {
            header(root, "Word deleted", backAsync, nullptr);
            return;
        }
        const Word& w = words().at(idx_);
        header(root, w.name, backAsync, nullptr);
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
        if (dev) onState(model().indexOf(w.deviceId));

        lv_obj_t* actions = box(col);
        lv_obj_set_size(actions, 296, 40);
        lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(actions, 6, 0);
        lv_obj_t* rename = pill(actions, HD_ICON_PENCIL, "Rename", 94, 36);
        lv_obj_add_event_cb(rename, onRename, LV_EVENT_CLICKED, this);
        lv_obj_t* again = pill(actions, HD_ICON_MIC, "Teach again", 124, 36);
        lv_obj_add_event_cb(again, onAgain, LV_EVENT_CLICKED, this);
        del_ = pill(actions, HD_ICON_TRASH_2, nullptr, 66, 36);
        lv_obj_add_event_cb(del_, onDelete, LV_EVENT_CLICKED, this);
    }

    void onState(int i) override {
        if (!status_ || i < 0 || idx_ >= words().count()) return;
        if (strcmp(model().config->devices[i].id, words().at(idx_).deviceId) != 0) return;
        char st[40];
        uint32_t color;
        statusLine(i, st, sizeof(st), color);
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
        lv_async_call([](void* u) { navigate(PageId::VoiceRename, static_cast<WordPage*>(u)->idx_); },
                      lv_event_get_user_data(e));
    }

    static void onAgain(lv_event_t* e) {
        haptic();
        lv_async_call([](void* u) { navigate(PageId::VoiceTeach, static_cast<WordPage*>(u)->idx_); },
                      lv_event_get_user_data(e));
    }

    static void onDelete(lv_event_t* e) {
        auto* p = static_cast<WordPage*>(lv_event_get_user_data(e));
        haptic();
        if (!p->armedUntil_) {  // first tap arms, a second tap within 3 s deletes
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
    bool rebuildOnConfigChange() const override { return false; }

    void build(lv_obj_t* root) override {
        lv_obj_t* b = backButton(root);
        lv_obj_set_pos(b, 4, 2);
        lv_obj_add_event_cb(b, backAsync, LV_EVENT_CLICKED, nullptr);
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

// ================================================================ Teach

class TeachPage : public MeterPage {
public:
    explicit TeachPage(int wordIndex) : again_(wordIndex) {}
    ~TeachPage() override { delete input_; }
    bool isRoot() const override { return false; }
    bool rebuildOnConfigChange() const override { return false; }

    void build(lv_obj_t* root) override {
        root_ = root;
        startMeter();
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

    void onEvent(const AppEvent& e) override {
        if (e.kind != EventKind::Voice || Capture(e.index) != Capture::Take || stage_ != Stage::Takes) return;
        const TakeResult& t = service().lastTake();
        switch (t.stage) {
            case TakeResult::Stage::Thinking: setStatus("Thinking...", kText2); return;
            case TakeResult::Stage::Failed: setStatus("The microphone didn't start - try again", kError); return;
            case TakeResult::Stage::Done: takeDone(t); return;
            default: return;
        }
    }

    bool onButton(int b) override {
        if (b == 0) {
            if (!service().busy()) stepBack();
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

    void meter() override {
        if (stage_ == Stage::Takes && btn_) updateMeter(btn_, arc_);
    }

    void clearRoot() {
        delete input_;  // before its widgets go
        input_ = nullptr;
        btn_ = arc_ = status_ = dots_ = nullptr;
        lv_obj_clean(root_);
    }

    static void onBack(lv_event_t* e) {
        auto* p = static_cast<TeachPage*>(lv_event_get_user_data(e));
        haptic();
        if (!service().busy()) lv_async_call([](void* u) { static_cast<TeachPage*>(u)->stepBack(); }, p);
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
        const UiModel& m = model();
        int shown = 0;
        for (int i = 0; i < m.config->deviceCount; ++i) {
            if (!switchable(i)) continue;
            const DeviceConfig& d = m.config->devices[i];
            char st[40];
            uint32_t color;
            statusLine(i, st, sizeof(st), color);
            char sub[64];
            snprintf(sub, sizeof(sub), "%s \xE2\x80\xA2 %s", d.driver == DriverType::Shelly ? "Shelly" : "Tuya", st);
            lv_obj_t* r = row(col, glyphFor(d.type), accentFor(d.type), d.name, sub, color);
            if (!strcmp(d.id, deviceId_)) lv_obj_set_style_bg_color(r, c(kRaised), 0);
            lv_obj_set_user_data(r, reinterpret_cast<void*>(intptr_t(i)));
            lv_obj_add_event_cb(r, onDevice, LV_EVENT_CLICKED, this);
            ++shown;
        }
        if (!shown) {
            lv_obj_t* l = label(col, "No Shelly or Tuya devices yet.\nAdd them in Settings > Devices first.", fCaption(),
                                kText2);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_margin_top(l, 30, 0);
        }
    }

    static void onDevice(lv_event_t* e) {
        auto* p = static_cast<TeachPage*>(lv_event_get_user_data(e));
        const int i = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
        haptic();
        copyStr(p->deviceId_, model().config->devices[i].id);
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
        for (const auto& k : kRows) {
            char title[48];
            snprintf(title, sizeof(title), "%s %s", k.title, dev ? dev : "");
            lv_obj_t* r = row(col, k.glyph, k.a == WordAction::Off ? kText2 : kLight, title, k.sub, kMuted);
            if (visitedAction_ && k.a == action_) lv_obj_set_style_bg_color(r, c(kRaised), 0);
            lv_obj_set_user_data(r, reinterpret_cast<void*>(intptr_t(k.a)));
            lv_obj_add_event_cb(r, onAction, LV_EVENT_CLICKED, this);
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
        oneLine(s, 264);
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
        if (stage_ != Stage::Takes || service().busy()) return;
        haptic();
        if (!service().recordTake()) return;
        char line[48];
        snprintf(line, sizeof(line), "Listening... take %d of %d", k_ + 1, kTakes);
        setStatus(line, kLight);
    }

    void takeDone(const TakeResult& t) {
        if (t.peak < voice::kQuietPeak) {
            board().haptic(Haptic::Error);
            setStatus("Too quiet - say it a bit louder, then tap again", kWarning);
            return;
        }
        memcpy(takes_ + k_ * kDim, t.embedding, sizeof(float) * kDim);
        ++k_;
        HD_LOG("TEACH", "\"%s\" take %d of %d: peak %.3f, encoder %.1f ms", name_, k_, kTakes, t.peak,
               t.timing.encoderUs / 1000.0f);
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
        char line[128];
        int w = snprintf(line, sizeof(line), "\"%s\" take consistency", name_);
        for (int i = 0; i < kTakes && w < int(sizeof(line)) - 8; ++i) {
            w += snprintf(line + w, sizeof(line) - w, " %.2f", consistency[i]);
        }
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
        snprintf(line, sizeof(line),
                 "\"%s\" sounds like \"%s\" (similarity %.2f).\nThey may get mixed up: Listen will often\nanswer \"Not sure\". A more different word works better.",
                 name_, words().at(other).name, sim);
        lv_obj_t* l = label(col, line, fCaption(), kText2);
        lv_obj_set_width(l, 288);
        lv_obj_set_style_text_line_space(l, 3, 0);
        lv_obj_t* r = box(col);
        lv_obj_set_size(r, 296, 40);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(r, 8, 0);
        lv_obj_t* keep = pill(r, HD_ICON_CHECK, "Save anyway", 144, 36);
        lv_obj_add_event_cb(
            keep,
            [](lv_event_t* e) {
                haptic();
                lv_async_call([](void* u) { static_cast<TeachPage*>(u)->save(); }, lv_event_get_user_data(e));
            },
            LV_EVENT_CLICKED, this);
        lv_obj_t* redo = pill(r, HD_ICON_ROTATE_CW, "Start over", 144, 36);
        lv_obj_add_event_cb(
            redo,
            [](lv_event_t* e) {
                haptic();
                lv_async_call([](void* u) { static_cast<TeachPage*>(u)->showTakes(); }, lv_event_get_user_data(e));
            },
            LV_EVENT_CLICKED, this);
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
        const char* dev = deviceName(deviceId_);
        HD_LOG("TEACH", "Saved \"%s\" as %s: %s %s (%d words)", name_, w.id, dev ? dev : deviceId_,
               voice::actionVerb(action_), words().count());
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
        lv_obj_t* r = box(col);
        lv_obj_set_size(r, 296, 40);
        lv_obj_set_style_margin_top(r, 8, 0);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(r, 8, 0);
        lv_obj_t* tryIt = pill(r, HD_ICON_MIC, "Try it", 120, 36);
        lv_obj_add_event_cb(
            tryIt,
            [](lv_event_t*) {
                haptic();
                lv_async_call([](void*) { replace(PageId::VoiceListen, 0); }, nullptr);
            },
            LV_EVENT_CLICKED, nullptr);
        lv_obj_t* another = pill(r, HD_ICON_PLUS, "Teach another", 144, 36);
        lv_obj_add_event_cb(
            another,
            [](lv_event_t*) {
                haptic();
                lv_async_call([](void*) { replace(PageId::VoiceTeach, -1); }, nullptr);
            },
            LV_EVENT_CLICKED, nullptr);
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

}  // namespace

Page* createVoicePage(PageId id, int arg) {
    switch (id) {
        case PageId::Voice: return new VoicePage();
        case PageId::VoiceWord: return new WordPage(arg);
        case PageId::VoiceTeach: return new TeachPage(arg);
        case PageId::VoiceRename: return new RenamePage(arg);
        default: return new ListenPage(arg == 1);
    }
}

void showVoiceListen() {
    if (!gListenShowing) navigate(PageId::VoiceListen, 0);
}

}  // namespace ui
}  // namespace hd
