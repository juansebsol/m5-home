#include "hardware/Board.h"

#include <M5Unified.h>
#include <esp_mac.h>
#include <esp_sntp.h>
#include <utility/led/LED_Strip_Class.hpp>
#include <sys/time.h>

#include <ctime>
#include <memory>

#include "core/Log.h"

namespace hd {

namespace {
constexpr int kLedPin = 25;    // Core2 for AWS LED bar (10 x SK6812)
constexpr size_t kLedCount = 10;
constexpr uint8_t kDimPercent = 8;
}  // namespace

Board& board() {
    static Board b;
    return b;
}

void Board::begin(bool withMic) {
    Serial.setRxBufferSize(4096);
    Serial.begin(115200);

    auto cfg = M5.config();
    cfg.serial_baudrate = 0;  // started above with a larger RX buffer
    cfg.clear_display = true;
    cfg.output_power = true;
    cfg.internal_mic = withMic;  // Home Deck: off. Home Deck Voice: on (the speaker stays off: they share I2S)
    cfg.internal_spk = false;
    cfg.internal_imu = true;
    cfg.internal_rtc = true;
    M5.begin(cfg);
    // Landscape 320x240 regardless of the panel's native orientation.
    if (M5.Display.width() < M5.Display.height()) M5.Display.setRotation((M5.Display.getRotation() + 1) % 4);

    HD_LOG("HARDWARE", "Board %s, PMIC %s, display %dx%d", boardName(), pmicName(), M5.Display.width(),
           M5.Display.height());

    // Seed system time from the battery-backed RTC so protocol timestamps are
    // sane without internet access.
    if (M5.Rtc.isEnabled()) {
        auto dt = M5.Rtc.getDateTime();
        if (dt.date.year >= 2024) {
            std::tm t{};
            t.tm_year = dt.date.year - 1900;
            t.tm_mon = dt.date.month - 1;
            t.tm_mday = dt.date.date;
            t.tm_hour = dt.time.hours;
            t.tm_min = dt.time.minutes;
            t.tm_sec = dt.time.seconds;
            setenv("TZ", "UTC0", 1);
            tzset();
            timeval tv{mktime(&t), 0};
            settimeofday(&tv, nullptr);
            HD_LOG("HARDWARE", "System time set from RTC: %04d-%02d-%02d %02d:%02d UTC", dt.date.year, dt.date.month,
                   dt.date.date, dt.time.hours, dt.time.minutes);
        } else {
            HD_LOG("HARDWARE", "RTC not set yet (will sync when internet is available)");
        }
    }

    // LED bar via M5Unified's RMT strip driver.
    {
        auto bus = std::make_shared<m5::LedBus_RMT>();
        auto bcfg = bus->getConfig();
        bcfg.pin_data = kLedPin;
        bus->setConfig(bcfg);
        auto strip = std::make_shared<m5::LED_Strip_Class>();
        auto scfg = strip->getConfig();
        scfg.led_count = kLedCount;
        scfg.color_order = m5::LED_Strip_Class::config_t::color_order_grb;
        strip->setConfig(scfg);
        strip->setBus(bus);
        M5.Led.setLedInstance(strip);
        ledAvailable_ = M5.Led.begin();
        if (ledAvailable_) {
            M5.Led.setBrightness(40);
            M5.Led.setAllColor(0, 0, 0);
            M5.Led.display();
        }
    }

    lastActivity_ = millis();
    applyBrightness(brightness_);
}

const char* Board::macAddress() const {
    static char buf[18];
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return buf;
}

const char* Board::boardName() const {
    switch (M5.getBoard()) {
        case m5::board_t::board_M5StackCore2: return "M5Stack Core2 / Core2 for AWS";
        case m5::board_t::board_M5Tough: return "M5Stack Tough";
        default: return "unknown";
    }
}

const char* Board::pmicName() const {
    switch (M5.Power.getType()) {
        case m5::Power_Class::pmic_axp192: return "AXP192";
        case m5::Power_Class::pmic_axp2101: return "AXP2101";
        default: return "unknown";
    }
}

void Board::applyBrightness(uint8_t pct) {
    pct = pct > 100 ? 100 : pct;
    M5.Display.setBrightness(uint8_t(pct * 255 / 100));
}

void Board::setBrightness(uint8_t percent) {
    brightness_ = percent < 5 ? 5 : (percent > 100 ? 100 : percent);
    if (!asleep_ && !dimmed_) applyBrightness(brightness_);
}

void Board::sleepScreen() {
    asleep_ = true;
    M5.Display.sleep();
    M5.Display.setBrightness(0);
    HD_LOG("HARDWARE", "Display sleeping");
}

void Board::wakeScreen() {
    if (asleep_) M5.Display.wakeup();
    // The touch that wakes or brightens the screen must not also press a control.
    if (asleep_ || dimmed_) swallowTouch_ = true;
    asleep_ = false;
    dimmed_ = false;
    applyBrightness(brightness_);
}

void Board::activity(uint32_t nowMs) {
    lastActivity_ = nowMs;
    if (asleep_ || dimmed_) wakeScreen();
}

void Board::setLedEnabled(bool en) {
    ledOn_ = en && ledAvailable_;
    if (!ledOn_ && ledAvailable_) {
        M5.Led.setAllColor(0, 0, 0);
        M5.Led.display();
    }
}

void Board::haptic(Haptic h) {
    if (!hapticsOn_) return;
    uint32_t ms = h == Haptic::Tap ? 35 : h == Haptic::Success ? 60 : h == Haptic::Wake ? 220 : 160;
    M5.Power.setVibration(h == Haptic::Tap ? 180 : h == Haptic::Wake ? 255 : 220);
    vibrateUntil_ = millis() + ms;
}

void Board::led(LedSignal s) {
    if (!ledOn_) return;
    uint8_t r = 0, g = 0, b = 0;
    switch (s) {
        case LedSignal::Success: r = 20; g = 110; b = 50; break;
        case LedSignal::Failure: r = 140; g = 20; b = 20; break;
        case LedSignal::Setup: r = 20; g = 60; b = 160; break;
        default: break;
    }
    M5.Led.setAllColor(r, g, b);
    M5.Led.display();
    ledUntil_ = s == LedSignal::Off || s == LedSignal::Setup ? 0 : millis() + 600;
}

void Board::glow(uint8_t r, uint8_t g, uint8_t b, uint32_t ms) {
    if (!ledAvailable_) return;
    M5.Led.setAllColor(r, g, b);
    M5.Led.display();
    ledUntil_ = millis() + ms;
}

void Board::glowOff() {
    if (!ledAvailable_) return;
    M5.Led.setAllColor(0, 0, 0);
    M5.Led.display();
    ledUntil_ = 0;
}

void Board::loop(uint32_t now) {
    if (vibrateUntil_ && int32_t(now - vibrateUntil_) >= 0) {
        M5.Power.setVibration(0);
        vibrateUntil_ = 0;
    }
    if (ledUntil_ && int32_t(now - ledUntil_) >= 0) {
        M5.Led.setAllColor(0, 0, 0);
        M5.Led.display();
        ledUntil_ = 0;
    }

    if (now - lastPowerPoll_ > 5000 || lastPowerPoll_ == 0) {
        lastPowerPoll_ = now;
        battery_ = M5.Power.getBatteryLevel();
        charging_ = M5.Power.isCharging() == m5::Power_Class::is_charging;
        vbus_ = M5.Power.getVBUSVoltage() > 4000;
    }

    // Screen timeout: dim first, then sleep.
    if (timeoutS_ > 0 && !asleep_) {
        const uint32_t idle = now - lastActivity_;
        if (!dimmed_ && idle > uint32_t(timeoutS_) * 1000u) {
            dimmed_ = true;
            applyBrightness(kDimPercent);
        } else if (dimmed_ && idle > uint32_t(timeoutS_) * 1000u + 15000u) {
            sleepScreen();
        }
    }

    // Persist internet time into the RTC once it is valid (after SNTP).
    if (!rtcWritten_ && now - lastRtcSync_ > 10000) {
        lastRtcSync_ = now;
        time_t t = time(nullptr);
        const bool synced = esp_sntp_enabled() && sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
        if (synced && t > 1735689600 /* 2025-01-01 */ && M5.Rtc.isEnabled()) {
            std::tm* u = gmtime(&t);
            m5::rtc_datetime_t dt;
            dt.date.year = int16_t(u->tm_year + 1900);
            dt.date.month = int8_t(u->tm_mon + 1);
            dt.date.date = int8_t(u->tm_mday);
            dt.date.weekDay = int8_t(u->tm_wday);
            dt.time.hours = int8_t(u->tm_hour);
            dt.time.minutes = int8_t(u->tm_min);
            dt.time.seconds = int8_t(u->tm_sec);
            M5.Rtc.setDateTime(dt);
            rtcWritten_ = true;
            HD_LOG("HARDWARE", "RTC updated from network time");
        }
    }
}

}  // namespace hd
