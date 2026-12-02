#include "drivers/ir/IrCodec.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hd {
namespace ir {

namespace {

// Nominal timings (µs).
constexpr uint16_t kNecHdrMark = 9000, kNecHdrSpace = 4500;
constexpr uint16_t kSamsungHdrMark = 4500, kSamsungHdrSpace = 4500;
constexpr uint16_t kBitMark = 560, kZeroSpace = 560, kOneSpace = 1690;
constexpr uint16_t kSonyHdrMark = 2400, kSonySpace = 600, kSonyZero = 600, kSonyOne = 1200;
constexpr uint32_t kSonyFramePeriod = 45000;
constexpr uint32_t kNecFramePeriod = 108000;  // NEC and Samsung frames repeat every 108 ms
constexpr uint16_t kNecRepeatSpace = 2250;

// Demodulating receivers stretch marks and shrink spaces by ~100 µs, so the
// match is relative (30 %) plus an absolute allowance.
bool near(uint32_t v, uint32_t nominal) {
    const uint32_t tol = nominal * 30 / 100 + 150;
    return v + tol >= nominal && v <= nominal + tol;
}

bool decodePulseDistance(const uint16_t* d, size_t n, uint16_t hdrMark, uint16_t hdrSpace, uint32_t& code) {
    // header (2) + 32 bits (64) + stop mark (1)
    if (n != 67 || !near(d[0], hdrMark) || !near(d[1], hdrSpace)) return false;
    code = 0;
    for (int bit = 0; bit < 32; ++bit) {
        const uint16_t mark = d[2 + bit * 2];
        const uint16_t space = d[3 + bit * 2];
        if (!near(mark, kBitMark)) return false;
        if (near(space, kOneSpace)) {
            code |= 1u << bit;
        } else if (!near(space, kZeroSpace)) {
            return false;
        }
    }
    return near(d[66], kBitMark);
}

bool decodeSony(const uint16_t* d, size_t n, uint8_t& bits, uint32_t& code) {
    // header mark + space, then per bit a mark (600/1200) and a space (600);
    // the space after the last bit merges into the inter-frame gap.
    if (n < 25 || !near(d[0], kSonyHdrMark) || !near(d[1], kSonySpace)) return false;
    const size_t nbits = (n - 1) / 2;
    if (nbits != 12 && nbits != 15 && nbits != 20) return false;
    code = 0;
    for (size_t bit = 0; bit < nbits; ++bit) {
        const uint16_t mark = d[2 + bit * 2];
        const bool one = mark > (kSonyZero + kSonyOne) / 2;  // closest nominal wins
        if (!near(mark, one ? kSonyOne : kSonyZero)) return false;
        if (one) code |= 1u << bit;
        if (bit + 1 < nbits && !near(d[3 + bit * 2], kSonySpace)) return false;
    }
    bits = uint8_t(nbits);
    return true;
}

size_t put(uint16_t* out, size_t cap, size_t& i, uint32_t v) {
    if (i >= cap) return 0;
    out[i++] = uint16_t(v > 65535 ? 65535 : v);
    return 1;
}

}  // namespace

const char* protocolName(Protocol p) {
    switch (p) {
        case Protocol::Nec: return "NEC";
        case Protocol::Samsung: return "SAMSUNG";
        case Protocol::Sony: return "SONY";
        default: return "RAW";
    }
}

bool fromCapture(const uint32_t* durations, size_t n, Signal& out) {
    out = Signal();
    // A frame starts and ends with a mark: odd count. Drop a trailing space.
    if (n % 2 == 0 && n > 0) --n;
    if (n < 11 || n > kMaxRaw) return false;
    for (size_t i = 0; i < n; ++i) {
        const uint32_t v = durations[i];
        if (v < 100 || v > 30000) return false;  // glitch or not an IR frame
        out.raw[i] = uint16_t(v);
    }
    // First mark: RC5 ~900 µs ... NEC 9 ms.
    if (out.raw[0] < 300 || out.raw[0] > 12000) return false;
    out.count = uint16_t(n);

    uint32_t code = 0;
    uint8_t bits = 0;
    if (decodePulseDistance(out.raw, n, kNecHdrMark, kNecHdrSpace, code)) {
        out.protocol = Protocol::Nec;
        out.bits = 32;
        out.code = code;
    } else if (decodePulseDistance(out.raw, n, kSamsungHdrMark, kSamsungHdrSpace, code)) {
        out.protocol = Protocol::Samsung;
        out.bits = 32;
        out.code = code;
    } else if (decodeSony(out.raw, n, bits, code)) {
        out.protocol = Protocol::Sony;
        out.bits = bits;
        out.code = code;
    }
    return true;
}

size_t encode(const Signal& s, uint16_t* out, size_t cap) {
    size_t i = 0;
    switch (s.protocol) {
        case Protocol::Nec:
        case Protocol::Samsung: {
            // A real remote never sends just one frame, even on a quick tap:
            // NEC follows with a repeat code, Samsung repeats the whole frame.
            const bool nec = s.protocol == Protocol::Nec;
            uint32_t frameUs = 0;
            auto add = [&](uint32_t v) { frameUs += v; return put(out, cap, i, v); };
            if (!add(nec ? kNecHdrMark : kSamsungHdrMark)) return 0;
            if (!add(nec ? kNecHdrSpace : kSamsungHdrSpace)) return 0;
            for (int bit = 0; bit < 32; ++bit) {
                if (!add(kBitMark)) return 0;
                if (!add((s.code >> bit) & 1 ? kOneSpace : kZeroSpace)) return 0;
            }
            if (!add(kBitMark)) return 0;
            const size_t frameLen = i;
            if (!put(out, cap, i, kNecFramePeriod - frameUs)) return 0;  // gap to the next frame
            if (nec) {
                if (!put(out, cap, i, kNecHdrMark) || !put(out, cap, i, kNecRepeatSpace) || !put(out, cap, i, kBitMark)) {
                    return 0;
                }
            } else {
                for (size_t k = 0; k < frameLen; ++k) {
                    if (!put(out, cap, i, out[k])) return 0;
                }
            }
            return i;
        }
        case Protocol::Sony: {
            for (int frame = 0; frame < 3; ++frame) {
                uint32_t frameUs = 0;
                auto add = [&](uint32_t v) { frameUs += v; return put(out, cap, i, v); };
                if (!add(kSonyHdrMark) || !add(kSonySpace)) return 0;
                for (int bit = 0; bit < s.bits; ++bit) {
                    if (!add((s.code >> bit) & 1 ? kSonyOne : kSonyZero)) return 0;
                    if (bit + 1 < s.bits && !add(kSonySpace)) return 0;
                }
                if (frame < 2 && !put(out, cap, i, frameUs < kSonyFramePeriod ? kSonyFramePeriod - frameUs : kSonySpace)) {
                    return 0;
                }
            }
            return i;
        }
        default:
            if (s.count > cap || s.count == 0) return 0;
            memcpy(out, s.raw, s.count * sizeof(uint16_t));
            return s.count;
    }
}

std::string serialize(const Signal& s) {
    char buf[32];
    if (s.protocol != Protocol::Raw) {
        snprintf(buf, sizeof(buf), "%s:%u:%lX", protocolName(s.protocol), s.bits, (unsigned long)s.code);
        return buf;
    }
    std::string out = "RAW:";
    for (uint16_t i = 0; i < s.count; ++i) {
        if (i) out += ',';
        snprintf(buf, sizeof(buf), "%u", s.raw[i]);
        out += buf;
    }
    return out;
}

bool deserialize(const char* text, Signal& out) {
    out = Signal();
    if (!text) return false;
    if (!strncmp(text, "RAW:", 4)) {
        const char* p = text + 4;
        while (*p) {
            char* end = nullptr;
            const unsigned long v = strtoul(p, &end, 10);
            if (end == p || v == 0 || v > 65535 || out.count >= kMaxRaw) return false;
            out.raw[out.count++] = uint16_t(v);
            p = *end == ',' ? end + 1 : end;
            if (*end && *end != ',') return false;
        }
        return out.count >= 11 && out.count % 2 == 1;
    }
    char name[12] = {};
    const char* colon = strchr(text, ':');
    if (!colon || size_t(colon - text) >= sizeof(name)) return false;
    memcpy(name, text, size_t(colon - text));
    char* end = nullptr;
    const unsigned long bits = strtoul(colon + 1, &end, 10);
    if (*end != ':') return false;
    const unsigned long code = strtoul(end + 1, nullptr, 16);
    if (!strcmp(name, "NEC") && bits == 32) {
        out.protocol = Protocol::Nec;
    } else if (!strcmp(name, "SAMSUNG") && bits == 32) {
        out.protocol = Protocol::Samsung;
    } else if (!strcmp(name, "SONY") && (bits == 12 || bits == 15 || bits == 20)) {
        out.protocol = Protocol::Sony;
    } else {
        return false;
    }
    out.bits = uint8_t(bits);
    out.code = uint32_t(code);
    return true;
}

std::string describe(const Signal& s) {
    char buf[40];
    switch (s.protocol) {
        case Protocol::Nec: snprintf(buf, sizeof(buf), "NEC 0x%08lX", (unsigned long)s.code); break;
        case Protocol::Samsung: snprintf(buf, sizeof(buf), "Samsung 0x%08lX", (unsigned long)s.code); break;
        case Protocol::Sony: snprintf(buf, sizeof(buf), "Sony %u-bit 0x%lX", s.bits, (unsigned long)s.code); break;
        default: snprintf(buf, sizeof(buf), "Raw signal, %u pulses", s.count); break;
    }
    return buf;
}

}  // namespace ir
}  // namespace hd
