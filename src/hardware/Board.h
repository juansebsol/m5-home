// Home Deck — M5Stack Core2 hardware services (via M5Unified).
//
// Display brightness and sleep, battery/USB status, haptics, the RGB LED bar
// and RTC-backed system time. Must only be used from the UI task.
#pragma once

#include <cstdint>

namespace hd {

enum class Haptic : uint8_t { Tap, Success, Error, Wake };  // Wake: hands-free heard its wake word
enum class LedSignal : uint8_t { Off, Success, Failure, Setup };

class Board {
public:
    // withMic: also set up the built-in microphone (Home Deck Voice). Home Deck leaves it off.
    void begin(bool withMic = false);
    void loop(uint32_t nowMs);

    // Display
    void setBrightness(uint8_t percent);  // user setting, 5-100
    void setScreenTimeout(uint16_t seconds) { timeoutS_ = seconds; }
    void activity(uint32_t nowMs);       // touch or button seen
    bool screenAsleep() const { return asleep_; }
    // True once after a touch woke the screen: that touch must not act.
    bool consumeWake() { bool w = swallowTouch_; swallowTouch_ = false; return w; }

    // Feedback
    void setHapticsEnabled(bool en) { hapticsOn_ = en; }
    void setLedEnabled(bool en);
    void haptic(Haptic h);
    void led(LedSignal s);
    // Lights the LED bar for `ms` whatever the LED-feedback setting: for signals the user asked
    // for explicitly (hands-free waking). glowOff() ends it early.
    void glow(uint8_t r, uint8_t g, uint8_t b, uint32_t ms);
    void glowOff();

    // Power
    int batteryLevel() const { return battery_; }
    bool charging() const { return charging_; }
    bool externalPower() const { return vbus_; }

    const char* macAddress() const;  // Wi-Fi station MAC from eFuse
    const char* boardName() const;
    const char* pmicName() const;

private:
    void applyBrightness(uint8_t pct);
    void sleepScreen();
    void wakeScreen();

    uint8_t brightness_ = 70;
    uint16_t timeoutS_ = 120;
    uint32_t lastActivity_ = 0;
    bool dimmed_ = false;
    bool asleep_ = false;
    bool swallowTouch_ = false;

    bool hapticsOn_ = true;
    bool ledOn_ = false;
    bool ledAvailable_ = false;
    uint32_t vibrateUntil_ = 0;
    uint32_t ledUntil_ = 0;

    int battery_ = -1;
    bool charging_ = false;
    bool vbus_ = false;
    uint32_t lastPowerPoll_ = 0;
    uint32_t lastRtcSync_ = 0;
    bool rtcWritten_ = false;
};

Board& board();

}  // namespace hd
