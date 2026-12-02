// Home Deck — IR receiver/transmitter on a Grove port (M5Stack IR Unit).
//
// The unit has an IR LED (transmit) and a demodulating receiver on the two
// signal pins of one Grove port. Which port it is plugged into, and which pin
// is which, is found automatically: while learning, every port pin is watched
// and the pin that shows a valid remote frame is the receiver; the other pin
// of that port is the LED. The result is saved, so it only happens once.
//
// Capture uses GPIO edge interrupts with microsecond timestamps; sending uses
// the RMT peripheral with a 38 kHz carrier. Runs on the network task.
#pragma once

#include <cstdint>

#include "drivers/ir/IrCodec.h"

namespace hd {
namespace ir {

class IrPort {
public:
    enum class LearnState : uint8_t { Idle, Listening, Captured, TimedOut };

    // Known pins from storage (-1 = not detected yet).
    void configure(int rxPin, int txPin);
    bool hasTransmitter() const { return txPin_ >= 0; }
    int rxPin() const { return rxPin_; }
    int txPin() const { return txPin_; }
    // Grove port letter for the detected pins ('A', 'B', 'C'), or 0.
    char portName() const;

    void startLearning(uint32_t nowMs, uint32_t timeoutMs);
    void stopLearning();
    // Call often while learning. Returns the state; on Captured the signal is
    // in `captured()` and `rxPin()/txPin()` hold the (possibly new) pins.
    LearnState poll(uint32_t nowMs);
    const Signal& captured() const { return captured_; }
    bool pinsChanged() { bool c = pinsChanged_; pinsChanged_ = false; return c; }

    // Blocking for the length of the signal (~70 ms; Sony ~150 ms).
    bool send(const Signal& s, const char*& error);
    // Sends `s` while listening on the unit's own receiver (catches reflections,
    // e.g. off a hand held in front of it). Returns true if a frame came back.
    bool selfTest(const Signal& s, Signal& heard, const char*& error);

private:
    void attach();
    void detach();
    bool ensureTx(const char*& error);

    int rxPin_ = -1;
    int txPin_ = -1;
    bool txReady_ = false;
    bool learning_ = false;
    bool pinsChanged_ = false;
    uint32_t learnStart_ = 0;
    uint32_t learnTimeout_ = 0;
    Signal captured_;
};

}  // namespace ir
}  // namespace hd
