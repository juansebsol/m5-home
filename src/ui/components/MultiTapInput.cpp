#include "ui/components/MultiTapInput.h"

#include <Arduino.h>

#include <cctype>
#include <cstring>

#include "hardware/Board.h"
#include "ui/Theme.h"

namespace hd {
namespace ui {

using namespace theme;

namespace {

constexpr uint32_t kCommitMs = 1000;   // same-key taps within this window cycle
constexpr uint32_t kRevealMs = 900;    // last committed character stays visible
constexpr int kStripH = 28;
constexpr int kRowGap = 4;
constexpr int kColGap = 4;
constexpr int kSidePad = 6;

// Letters mode. The last character of each letter group is its digit.
const char* const kLetters[12] = {".-_@1", "abc2", "def3", "ghi4", "jkl5", "mno6",
                                  "pqrs7", "tuv8", "wxyz9", "!?#$%", " 0", "*&+=/"};
// Symbols mode covers every printable ASCII symbol plus digits.
const char* const kSymbols[12] = {".,-_", "@#$%", "&*+=", "!?'\"", "()[]", "{}<>",
                                  "/\\|~", ":;^`", "123", "456", " 0", "789"};

struct KeyRef {
    MultiTapInput* self;
    int index;
};
KeyRef gKeyRefs[12];

}  // namespace

const char* MultiTapInput::group(int key) const {
    return mode_ == Mode::Letters ? kLetters[key] : kSymbols[key];
}

char MultiTapInput::applyCase(char c) const {
    return case_ == Case::Lower ? c : char(toupper(static_cast<unsigned char>(c)));
}

void MultiTapInput::create(lv_obj_t* parent, int top, int leftInset, const Options& opts, Callback onAction,
                           void* ctx) {
    opts_ = opts;
    cb_ = onAction;
    ctx_ = ctx;
    const int width = lv_obj_get_width(parent);
    const int height = lv_obj_get_height(parent);

    // ---- field: [text][composing][cursor]  [eye]
    const int eyeW = opts.secret ? 40 : 0;
    lv_obj_t* field = box(parent);
    lv_obj_set_size(field, width - leftInset - 8 - (eyeW ? eyeW + 4 : 0), 36);
    lv_obj_set_pos(field, leftInset, top + 4);
    lv_obj_set_style_radius(field, 10, 0);
    lv_obj_set_style_bg_color(field, c(kSurface), 0);
    lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(field, 1, 0);
    lv_obj_set_style_border_color(field, c(kLight), 0);
    lv_obj_set_style_border_opa(field, LV_OPA_50, 0);
    lv_obj_set_style_pad_hor(field, 10, 0);
    lv_obj_set_flex_flow(field, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(field, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(field, 1, 0);

    placeholder_ = label(field, opts.placeholder, fBody(), kMuted);
    fieldText_ = label(field, "", fHeading(), kText);
    fieldCompose_ = label(field, "", fHeading(), kBg);
    lv_obj_set_style_bg_color(fieldCompose_, c(kLight), 0);
    lv_obj_set_style_bg_opa(fieldCompose_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(fieldCompose_, 4, 0);
    lv_obj_set_style_pad_hor(fieldCompose_, 2, 0);
    cursor_ = box(field);
    lv_obj_set_size(cursor_, 2, 20);
    lv_obj_set_style_bg_color(cursor_, c(kLight), 0);
    lv_obj_set_style_bg_opa(cursor_, LV_OPA_COVER, 0);
    lv_anim_t a;  // gentle blink
    lv_anim_init(&a);
    lv_anim_set_var(&a, cursor_);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_20);
    lv_anim_set_duration(&a, 550);
    lv_anim_set_reverse_duration(&a, 550);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_style_bg_opa(static_cast<lv_obj_t*>(o), lv_opa_t(v), 0); });
    lv_anim_start(&a);

    if (opts.secret) {
        eye_ = box(parent);
        lv_obj_set_size(eye_, eyeW, 36);
        lv_obj_set_pos(eye_, width - 8 - eyeW, top + 4);
        lv_obj_add_flag(eye_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(eye_, 10, 0);
        lv_obj_set_style_bg_color(eye_, c(kSurface), 0);
        lv_obj_set_style_bg_opa(eye_, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(eye_, c(kRaised), LV_STATE_PRESSED);
        lv_obj_t* ic = icon(eye_, HD_ICON_EYE, &hd_icons_20, kText2);
        lv_obj_center(ic);
        lv_obj_add_event_cb(
            eye_,
            [](lv_event_t* e) {
                auto* self = static_cast<MultiTapInput*>(lv_event_get_user_data(e));
                self->reveal_ = !self->reveal_;
                lv_label_set_text(lv_obj_get_child(self->eye_, 0), self->reveal_ ? HD_ICON_EYE_OFF : HD_ICON_EYE);
                board().haptic(Haptic::Tap);
                self->refresh();
            },
            LV_EVENT_CLICKED, this);
    }

    // ---- candidate strip + commit countdown
    const int stripY = top + 44;
    strip_ = box(parent);
    lv_obj_set_size(strip_, width, kStripH - 4);
    lv_obj_set_pos(strip_, 0, stripY);
    lv_obj_set_flex_flow(strip_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(strip_, 6, 0);
    hint_ = label(parent, opts.hint, fCaption(), kMuted);
    lv_obj_align(hint_, LV_ALIGN_TOP_MID, 0, stripY + 4);
    countdown_ = box(parent);
    lv_obj_set_size(countdown_, 0, 2);
    lv_obj_set_pos(countdown_, width / 2, stripY + kStripH - 3);
    lv_obj_set_style_bg_color(countdown_, c(kLight), 0);
    lv_obj_set_style_bg_opa(countdown_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(countdown_, 1, 0);

    // ---- keypad: 3 letter columns + 1 function column, 4 rows
    const int padTop = stripY + kStripH + 2;
    const int rowH = (height - padTop - 4 - 3 * kRowGap) / 4;
    const int colW = (width - 2 * kSidePad - 3 * kColGap) / 4;
    auto place = [&](lv_obj_t* k, int col, int row) {
        lv_obj_set_size(k, colW, rowH);
        lv_obj_set_pos(k, kSidePad + col * (colW + kColGap), padTop + row * (rowH + kRowGap));
        lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(k, 9, 0);
        lv_obj_set_style_bg_color(k, c(kRaised), 0);
        lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(k, c(kBorder), LV_STATE_PRESSED);
        lv_obj_set_style_transform_scale(k, 240, LV_STATE_PRESSED);
        lv_obj_set_style_transform_pivot_x(k, colW / 2, 0);
        lv_obj_set_style_transform_pivot_y(k, rowH / 2, 0);
    };
    for (int i = 0; i < 12; ++i) {
        lv_obj_t* k = box(parent);
        keys_[i] = k;
        place(k, i % 3, i / 3);
        keyMain_[i] = label(k, "", fTitle(), kText);
        lv_obj_align(keyMain_[i], LV_ALIGN_CENTER, 0, 0);
        keySub_[i] = label(k, "", fCaption(), kMuted);
        lv_obj_align(keySub_[i], LV_ALIGN_TOP_RIGHT, -6, 3);
        gKeyRefs[i] = {this, i};
        lv_obj_add_event_cb(k, keyEvent, LV_EVENT_PRESSED, &gKeyRefs[i]);
    }
    // Function column.
    lv_obj_t* bs = box(parent);
    place(bs, 3, 0);
    lv_obj_t* bsl = label(bs, LV_SYMBOL_BACKSPACE, fTitle(), kText);
    lv_obj_center(bsl);
    lv_obj_set_user_data(bs, reinterpret_cast<void*>(intptr_t(0)));
    lv_obj_add_event_cb(bs, sideEvent, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(bs, sideEvent, LV_EVENT_LONG_PRESSED_REPEAT, this);

    caseKey_ = box(parent);
    place(caseKey_, 3, 1);
    lv_obj_center(icon(caseKey_, HD_ICON_ARROW_BIG_UP, &hd_icons_20, kText2));
    lv_obj_set_user_data(caseKey_, reinterpret_cast<void*>(intptr_t(1)));
    lv_obj_add_event_cb(caseKey_, sideEvent, LV_EVENT_PRESSED, this);

    modeKey_ = box(parent);
    place(modeKey_, 3, 2);
    lv_obj_center(label(modeKey_, "#+=", fBody(), kText));
    lv_obj_set_user_data(modeKey_, reinterpret_cast<void*>(intptr_t(2)));
    lv_obj_add_event_cb(modeKey_, sideEvent, LV_EVENT_PRESSED, this);

    actionKey_ = box(parent);
    place(actionKey_, 3, 3);
    lv_obj_set_style_bg_color(actionKey_, c(kLight), 0);
    lv_obj_set_style_bg_color(actionKey_, c(0xC9AA72), LV_STATE_PRESSED);
    lv_obj_center(label(actionKey_, opts.action, fBody(), kBg));
    lv_obj_set_user_data(actionKey_, reinterpret_cast<void*>(intptr_t(3)));
    lv_obj_add_event_cb(actionKey_, sideEvent, LV_EVENT_CLICKED, this);

    relabelKeys();
    refresh();
    timer_ = lv_timer_create([](lv_timer_t* t) {
        static_cast<MultiTapInput*>(lv_timer_get_user_data(t))->tick(millis());
    }, 50, this);
}

MultiTapInput::~MultiTapInput() {
    if (timer_) lv_timer_delete(timer_);
    clear();
}

void MultiTapInput::relabelKeys() {
    for (int i = 0; i < 12; ++i) {
        const char* g = group(i);
        const size_t n = strlen(g);
        char main[12] = {};
        const char* sub = "";
        if (mode_ == Mode::Letters && i >= 1 && i <= 8) {
            // Letter keys: big letters, small digit.
            for (size_t k = 0; k + 1 < n && k < sizeof(main) - 1; ++k) main[k] = applyCase(g[k]);
            sub = nullptr;
            lv_label_set_text_fmt(keySub_[i], "%c", g[n - 1]);
        } else if (i == 10) {
            strcpy(main, "space");
            sub = "0";
        } else if (mode_ == Mode::Letters && i == 0) {
            strcpy(main, ".-_@");
            sub = "1";
        } else {
            strncpy(main, g, sizeof(main) - 1);
        }
        lv_label_set_text(keyMain_[i], main);
        if (sub) lv_label_set_text(keySub_[i], sub);
        lv_obj_set_style_text_font(keyMain_[i], i == 10 ? fBody() : fTitle(), 0);
    }
    // Shift: outline arrow = lowercase, lit arrow = next letter capital,
    // lit arrow with bar = caps lock. Not used for symbols, so it dims there.
    const bool shifted = case_ != Case::Lower;
    lv_label_set_text(lv_obj_get_child(caseKey_, 0), case_ == Case::Caps ? HD_ICON_ARROW_BIG_UP_DASH : HD_ICON_ARROW_BIG_UP);
    lv_obj_set_style_bg_color(caseKey_, c(shifted ? kLight : kRaised), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(caseKey_, 0), c(shifted ? kBg : kText2), 0);
    lv_obj_set_style_opa(caseKey_, mode_ == Mode::Letters ? LV_OPA_COVER : LV_OPA_30, 0);
    lv_label_set_text(lv_obj_get_child(modeKey_, 0), mode_ == Mode::Letters ? "#+=" : "abc");
}

void MultiTapInput::commit() {
    if (active_ < 0) return;
    active_ = -1;
    revealUntil_ = millis() + kRevealMs;
    if (case_ == Case::OnceUpper) {
        case_ = Case::Lower;
        relabelKeys();
    }
}

void MultiTapInput::onKey(int key) {
    const uint32_t now = millis();
    const char* g = group(key);
    const uint8_t n = uint8_t(strlen(g));
    if (key == active_ && now - lastTapMs_ < kCommitMs) {
        cycle_ = uint8_t((cycle_ + 1) % n);
        buf_[len_ - 1] = applyCase(g[cycle_]);
    } else {
        commit();
        if (len_ >= opts_.maxLength) {
            board().haptic(Haptic::Error);
            return;
        }
        active_ = key;
        cycle_ = 0;
        buf_[len_++] = applyCase(g[0]);
        buf_[len_] = '\0';
    }
    // Groups with a single real choice (none today) would commit immediately.
    lastTapMs_ = now;
    board().haptic(Haptic::Tap);
    refresh();
}

void MultiTapInput::backspace() {
    if (len_ == 0) return;
    buf_[--len_] = '\0';
    active_ = -1;
    revealUntil_ = 0;
    board().haptic(Haptic::Tap);
    refresh();
}

void MultiTapInput::clear() {
    memset(buf_, 0, sizeof(buf_));
    len_ = 0;
    active_ = -1;
}

void MultiTapInput::setText(const char* text) {
    clear();
    if (!text) return;
    size_t n = strlen(text);
    if (n > opts_.maxLength) n = opts_.maxLength;
    if (n >= sizeof(buf_)) n = sizeof(buf_) - 1;
    memcpy(buf_, text, n);
    buf_[n] = '\0';
    len_ = uint8_t(n);
    if (n && case_ == Case::OnceUpper) {  // continuing a name: no automatic capital
        case_ = Case::Lower;
        relabelKeys();
    }
    refresh();
}

void MultiTapInput::refresh() {
    if (!fieldText_) return;
    // Show only the tail that fits; the composing char is drawn separately.
    const uint8_t committed = active_ >= 0 ? len_ - 1 : len_;
    constexpr uint8_t kVisible = 14;
    const uint8_t start = committed > kVisible ? committed - kVisible : 0;
    char shown[kVisible * 3 + 4] = {};
    size_t w = 0;
    const bool showLast = millis() < revealUntil_;
    for (uint8_t i = start; i < committed; ++i) {
        const bool clear = !opts_.secret || reveal_ || (showLast && i == committed - 1);
        if (clear) {
            shown[w++] = buf_[i];
        } else {  // bullet U+2022
            shown[w++] = char(0xE2);
            shown[w++] = char(0x80);
            shown[w++] = char(0xA2);
        }
    }
    shown[w] = '\0';
    lv_label_set_text(fieldText_, shown);
    lv_obj_set_flag(placeholder_, LV_OBJ_FLAG_HIDDEN, len_ > 0);

    if (active_ >= 0) {
        char ch[2] = {buf_[len_ - 1], 0};
        lv_label_set_text(fieldCompose_, ch[0] == ' ' ? "_" : ch);
        lv_obj_remove_flag(fieldCompose_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(fieldCompose_, LV_OBJ_FLAG_HIDDEN);
    }

    // Candidate strip.
    lv_obj_clean(strip_);
    if (active_ >= 0) {
        lv_obj_add_flag(hint_, LV_OBJ_FLAG_HIDDEN);
        const char* g = group(active_);
        for (uint8_t i = 0; g[i]; ++i) {
            const bool cur = i == cycle_;
            char t[8] = {applyCase(g[i]), 0};
            if (g[i] == ' ') strcpy(t, "space");
            lv_obj_t* pill = label(strip_, t, fBody(), cur ? kBg : kText2);
            lv_obj_set_style_bg_color(pill, c(cur ? kLight : kSurface), 0);
            lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(pill, 6, 0);
            lv_obj_set_style_pad_hor(pill, 7, 0);
            lv_obj_set_style_pad_ver(pill, 2, 0);
        }
    } else {
        lv_obj_remove_flag(hint_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(countdown_, 0);
    }

    if (opts_.showCount && active_ < 0) {
        lv_label_set_text_fmt(hint_, "%s  \xE2\x80\xA2  %u / %u", opts_.hint, len_, opts_.maxLength);
        lv_obj_set_style_text_color(hint_, c(len_ == opts_.maxLength ? kSuccess : kMuted), 0);
    }
    const bool ready = len_ >= opts_.minLength;
    lv_obj_set_style_bg_opa(actionKey_, ready ? LV_OPA_COVER : LV_OPA_40, 0);
}

void MultiTapInput::tick(uint32_t now) {
    if (!fieldText_) return;
    if (active_ >= 0) {
        const uint32_t elapsed = now - lastTapMs_;
        if (elapsed >= kCommitMs) {
            commit();
            refresh();
        } else {
            const int full = 120;
            const int w = full * int(kCommitMs - elapsed) / int(kCommitMs);
            lv_obj_set_width(countdown_, w);
            lv_obj_set_x(countdown_, (lv_obj_get_width(lv_obj_get_parent(countdown_)) - w) / 2);
        }
    } else if (revealUntil_ && now >= revealUntil_) {
        revealUntil_ = 0;
        refresh();
    }
}

void MultiTapInput::keyEvent(lv_event_t* e) {
    KeyRef* ref = static_cast<KeyRef*>(lv_event_get_user_data(e));
    ref->self->onKey(ref->index);
}

void MultiTapInput::sideEvent(lv_event_t* e) {
    auto* self = static_cast<MultiTapInput*>(lv_event_get_user_data(e));
    const int which = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target_obj(e))));
    switch (which) {
        case 0:
            self->backspace();
            break;
        case 1: {  // shift: tap = next letter upper, double-tap = caps lock, tap again = lower
            if (self->mode_ != Mode::Letters) return;
            const uint32_t now = millis();
            if (self->case_ == Case::OnceUpper && now - self->lastCaseTap_ < 400) {
                self->case_ = Case::Caps;
            } else {
                self->case_ = self->case_ == Case::Lower ? Case::OnceUpper : Case::Lower;
            }
            self->lastCaseTap_ = now;
            if (self->active_ >= 0) {  // re-case the char being composed
                self->buf_[self->len_ - 1] = self->applyCase(self->group(self->active_)[self->cycle_]);
            }
            board().haptic(Haptic::Tap);
            self->relabelKeys();
            self->refresh();
            break;
        }
        case 2:
            self->commit();
            self->mode_ = self->mode_ == Mode::Letters ? Mode::Symbols : Mode::Letters;
            board().haptic(Haptic::Tap);
            self->relabelKeys();
            self->refresh();
            break;
        case 3:
            if (self->len_ < self->opts_.minLength) {
                board().haptic(Haptic::Error);
                return;
            }
            self->commit();
            if (self->cb_) self->cb_(self->ctx_);
            break;
    }
}

}  // namespace ui
}  // namespace hd
