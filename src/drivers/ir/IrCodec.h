// Home Deck — infrared signal model (pure functions, host-tested).
//
// A captured signal is a list of mark/space durations in microseconds, as seen
// on a demodulating IR receiver: mark = carrier present, starting with a mark.
// Common protocols are recognised (NEC, Samsung, Sony SIRC) and re-generated
// with clean timings when sent; anything else is replayed exactly as captured
// ("RAW"), which covers almost every TV, soundbar and projector remote.
//
// Stored form (one string per button):
//   "NEC:32:20DF10EF"   "SAMSUNG:32:E0E040BF"   "SONY:12:A90"   "RAW:9000,4500,560,..."
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace hd {
namespace ir {

constexpr size_t kMaxRaw = 256;
constexpr uint32_t kCarrierHz = 38000;

enum class Protocol : uint8_t { Raw, Nec, Samsung, Sony };

struct Signal {
    Protocol protocol = Protocol::Raw;
    uint8_t bits = 0;
    uint32_t code = 0;     // bits in transmission order, LSB = first bit sent
    uint16_t count = 0;    // raw durations (always kept, used when protocol == Raw)
    uint16_t raw[kMaxRaw] = {};
};

// Cleans and classifies a capture. Returns false when it does not look like an
// IR remote frame (too short, glitches, out-of-range timings).
bool fromCapture(const uint32_t* durations, size_t n, Signal& out);

// Durations to transmit for one button press (Sony frames are sent 3 times,
// as real Sony remotes do). Returns the count written; 0 if `cap` is too small.
size_t encode(const Signal& s, uint16_t* out, size_t cap);

std::string serialize(const Signal& s);
bool deserialize(const char* text, Signal& out);

// "NEC 0x20DF10EF", "Sony 12-bit 0xA90", "Raw, 71 pulses".
std::string describe(const Signal& s);
const char* protocolName(Protocol p);

}  // namespace ir
}  // namespace hd
