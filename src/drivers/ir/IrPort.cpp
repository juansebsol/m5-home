#include "drivers/ir/IrPort.h"

#include <Arduino.h>
#include <esp_timer.h>

#include <cstring>

#include "core/Log.h"

namespace hd {
namespace ir {

namespace {

// Core2 Grove ports: A (red, 32/33), B (black, 26/36), C (blue, 13/14).
struct GrovePort {
    char name;
    int8_t pins[2];
};
constexpr GrovePort kPorts[] = {{'A', {32, 33}}, {'B', {26, 36}}, {'C', {13, 14}}};
constexpr int kPinCount = 6;
constexpr uint32_t kFrameGapUs = 30000;  // silence that ends a frame (before NEC repeats)
constexpr int kMaxEdges = kMaxRaw + 2;

struct Watch {
    int pin = -1;
    volatile uint16_t count = 0;
    volatile uint32_t last = 0;
    uint32_t edges[kMaxEdges] = {};
};
Watch gWatch[kPinCount];
int gWatchCount = 0;

void IRAM_ATTR onEdge(void* arg) {
    Watch* w = static_cast<Watch*>(arg);
    const uint32_t t = uint32_t(esp_timer_get_time());
    if (w->count < kMaxEdges) w->edges[w->count++] = t;
    w->last = t;
}

int partnerOf(int pin, char* port) {
    for (const GrovePort& p : kPorts) {
        if (p.pins[0] == pin || p.pins[1] == pin) {
            if (port) *port = p.name;
            return p.pins[0] == pin ? p.pins[1] : p.pins[0];
        }
    }
    return -1;
}

}  // namespace

void IrPort::configure(int rxPin, int txPin) {
    rxPin_ = rxPin;
    txPin_ = txPin;
    txReady_ = false;
}

char IrPort::portName() const {
    char name = 0;
    if (rxPin_ >= 0) partnerOf(rxPin_, &name);
    return name;
}

void IrPort::attach() {
    detach();
    gWatchCount = 0;
    auto watch = [&](int pin) {
        if (pin < 0 || pin == txPin_ || gWatchCount >= kPinCount) return;
        Watch& w = gWatch[gWatchCount++];
        w.pin = pin;
        w.count = 0;
        w.last = 0;
        pinMode(pin, pin >= 34 ? INPUT : INPUT_PULLUP);  // 34-39 have no pull-ups
        attachInterruptArg(digitalPinToInterrupt(pin), onEdge, &w, CHANGE);
    };
    // Every port pin except our own LED pin, so a unit moved to another port
    // is found again by simply learning a button.
    for (const GrovePort& p : kPorts) {
        watch(p.pins[0]);
        watch(p.pins[1]);
    }
}

void IrPort::detach() {
    for (int i = 0; i < gWatchCount; ++i) detachInterrupt(digitalPinToInterrupt(gWatch[i].pin));
    gWatchCount = 0;
}

void IrPort::startLearning(uint32_t nowMs, uint32_t timeoutMs) {
    learning_ = true;
    learnStart_ = nowMs;
    learnTimeout_ = timeoutMs;
    attach();
    HD_LOG("IR", "Listening for a remote (%d pins)", gWatchCount);
}

void IrPort::stopLearning() {
    if (!learning_) return;
    learning_ = false;
    detach();
}

IrPort::LearnState IrPort::poll(uint32_t nowMs) {
    if (!learning_) return LearnState::Idle;
    const uint32_t nowUs = uint32_t(esp_timer_get_time());
    for (int i = 0; i < gWatchCount; ++i) {
        Watch& w = gWatch[i];
        const uint16_t n = w.count;
        if (n == 0 || nowUs - w.last < kFrameGapUs) continue;
        // Frame finished on this pin: turn edge times into durations.
        static uint32_t durations[kMaxEdges];
        size_t m = 0;
        for (uint16_t k = 1; k < n && m < kMaxEdges; ++k) durations[m++] = w.edges[k] - w.edges[k - 1];
        Signal sig;
        const bool ok = n < kMaxEdges && ir::fromCapture(durations, m, sig);
        w.count = 0;  // ready for the next frame either way
        if (!ok) {
            HD_LOGD("IR", "Ignored %u edges on GPIO%d (not a remote frame)", n, w.pin);
            continue;
        }
        captured_ = sig;
        if (rxPin_ != w.pin) {
            char port = 0;
            const int tx = partnerOf(w.pin, &port);
            if (txReady_ && txPin_ >= 0 && txPin_ != tx) rmtDeinit(txPin_);
            rxPin_ = w.pin;
            txPin_ = tx;
            txReady_ = false;
            pinsChanged_ = true;
            HD_LOG("IR", "IR unit found on port %c (receiver GPIO%d, LED GPIO%d)", port, rxPin_, txPin_);
        }
        HD_LOG("IR", "Captured %s", describe(sig).c_str());
        HD_LOG("IR", "Raw: %s", serialize(sig).c_str());
        stopLearning();
        return LearnState::Captured;
    }
    if (nowMs - learnStart_ > learnTimeout_) {
        stopLearning();
        return LearnState::TimedOut;
    }
    return LearnState::Listening;
}

bool IrPort::ensureTx(const char*& error) {
    if (txReady_) return true;
    if (txPin_ < 0) {
        error = "IR unit not set up yet";
        return false;
    }
    if (!rmtInit(txPin_, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_2, 1000000) ||
        // Arduino core 3.x maps this flag to polarity_active_low (despite its header
        // comment), so `false` puts the carrier on the marks, where it belongs.
        !rmtSetCarrier(txPin_, true, false, kCarrierHz, 0.33f) || !rmtSetEOT(txPin_, 0)) {
        error = "Couldn't start the IR transmitter";
        return false;
    }
    txReady_ = true;
    return true;
}

bool IrPort::send(const Signal& s, const char*& error) {
    error = nullptr;
    if (!ensureTx(error)) return false;
    static uint16_t timings[kMaxRaw * 3 + 8];
    const size_t n = encode(s, timings, sizeof(timings) / sizeof(timings[0]));
    if (n == 0) {
        error = "Signal too long";
        return false;
    }
    // RMT symbols carry two durations: (mark, space) pairs; durations are 15-bit.
    static rmt_data_t symbols[kMaxRaw * 3 + 8];
    // RMT durations are 15-bit; longer gaps (between repeated frames) are split
    // into extra all-low symbols.
    const size_t maxSymbols = sizeof(symbols) / sizeof(symbols[0]);
    size_t k = 0;
    for (size_t i = 0; i < n && k + 2 < maxSymbols; i += 2) {
        rmt_data_t& d = symbols[k++];
        const uint32_t space = i + 1 < n ? timings[i + 1] : 100;
        d.level0 = 1;
        d.duration0 = timings[i] > 32767 ? 32767 : timings[i];
        d.level1 = 0;
        d.duration1 = space > 32767 ? 32767 : space;
        if (space > 32767) {
            const uint32_t extra = space - 32767;
            rmt_data_t& e = symbols[k++];
            e.level0 = 0;
            e.duration0 = extra / 2 ? extra / 2 : 1;
            e.level1 = 0;
            e.duration1 = extra - extra / 2 ? extra - extra / 2 : 1;
        }
    }
    if (!rmtWrite(txPin_, symbols, k, 1000)) {
        error = "IR transmit failed";
        return false;
    }
    HD_LOG("IR", "Sent %s", describe(s).c_str());
    return true;
}

bool IrPort::selfTest(const Signal& s, Signal& heard, const char*& error) {
    error = nullptr;
    if (rxPin_ < 0 || !ensureTx(error)) {
        if (!error) error = "IR unit not set up yet";
        return false;
    }
    const bool wasLearning = learning_;
    learning_ = false;
    attach();
    if (!send(s, error)) {
        detach();
        return false;
    }
    bool got = false;
    const uint32_t start = millis();
    while (millis() - start < 300 && !got) {
        delay(5);
        const uint32_t nowUs = uint32_t(esp_timer_get_time());
        for (int i = 0; i < gWatchCount; ++i) {
            Watch& w = gWatch[i];
            if (w.pin != rxPin_ || w.count == 0 || nowUs - w.last < kFrameGapUs) continue;
            static uint32_t durations[kMaxEdges];
            size_t m = 0;
            for (uint16_t k = 1; k < w.count && m < kMaxEdges; ++k) {
                const uint32_t dt = w.edges[k] - w.edges[k - 1];
                if (dt > 20000) break;  // send() blocks through repeats: keep the first frame
                durations[m++] = dt;
            }
            HD_LOG("IR", "Self-test: receiver saw %u edges", w.count);
            got = fromCapture(durations, m, heard);
            if (got) HD_LOG("IR", "Self-test heard: %s / raw %s", describe(heard).c_str(), serialize(heard).c_str());
            w.count = 0;
            break;
        }
    }
    detach();
    learning_ = wasLearning;
    if (!got) error = "Receiver heard nothing back";
    return got;
}

}  // namespace ir
}  // namespace hd
