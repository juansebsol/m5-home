// Home Deck — phone-style multi-tap text entry for the 320x240 screen.
//
// Nine large letter keys (abc2, def3 ... wxyz9), space/0 and punctuation; tap a
// key repeatedly to cycle its characters. A candidate strip shows the key's
// characters with the current one highlighted and a countdown until it is
// committed; tapping another key commits immediately. Right column:
// backspace (hold to repeat), case (abc / Abc / ABC), symbols, and the action.
#pragma once

#include <lvgl.h>

#include <cstdint>

namespace hd {
namespace ui {

class MultiTapInput {
public:
    using Callback = void (*)(void* ctx);

    struct Options {
        const char* placeholder = "";
        const char* action = "Done";
        bool secret = false;
        uint8_t minLength = 0;   // action key looks disabled below this
        uint8_t maxLength = 63;
        bool showCount = false;  // "n / max" next to the field hint
        const char* hint = "Tap a key again to cycle its letters";
    };

    // Builds the field row (left of `leftInset` is left free for a back button),
    // the candidate strip and the keypad, filling `parent` from `top` down.
    void create(lv_obj_t* parent, int top, int leftInset, const Options& opts, Callback onAction, void* ctx);
    const char* text() const { return buf_; }
    void clear();
    // Pre-fills the field (e.g. a name the device already has). Call after create().
    void setText(const char* text);
    ~MultiTapInput();  // the widgets themselves are owned by `parent`

private:
    enum class Mode : uint8_t { Letters, Symbols };
    enum class Case : uint8_t { Lower, OnceUpper, Caps };

    void tick(uint32_t nowMs);  // commit timing + countdown (own 50 ms timer)
    void onKey(int key);
    void commit();
    void backspace();
    void refresh();
    void relabelKeys();
    const char* group(int key) const;
    char applyCase(char c) const;

    static void keyEvent(lv_event_t* e);
    static void sideEvent(lv_event_t* e);

    Options opts_;
    Callback cb_ = nullptr;
    void* ctx_ = nullptr;

    lv_obj_t* fieldText_ = nullptr;
    lv_obj_t* fieldCompose_ = nullptr;
    lv_obj_t* cursor_ = nullptr;
    lv_obj_t* placeholder_ = nullptr;
    lv_obj_t* eye_ = nullptr;
    lv_obj_t* strip_ = nullptr;
    lv_obj_t* hint_ = nullptr;
    lv_obj_t* countdown_ = nullptr;
    lv_obj_t* keys_[12] = {};
    lv_obj_t* keyMain_[12] = {};
    lv_obj_t* keySub_[12] = {};
    lv_obj_t* caseKey_ = nullptr;
    lv_obj_t* modeKey_ = nullptr;
    lv_obj_t* actionKey_ = nullptr;
    lv_timer_t* timer_ = nullptr;

    char buf_[72] = {};
    uint8_t len_ = 0;
    int active_ = -1;      // key currently cycling (its char is the last in buf_)
    uint8_t cycle_ = 0;
    uint32_t lastTapMs_ = 0;
    uint32_t revealUntil_ = 0;  // briefly show the last committed char
    bool reveal_ = false;
    Mode mode_ = Mode::Letters;
    Case case_ = Case::Lower;
    uint32_t lastCaseTap_ = 0;
};

}  // namespace ui
}  // namespace hd
