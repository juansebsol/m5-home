// IR codec: decoding captures with realistic receiver distortion, re-encoding,
// storage strings and rejection of noise.
#include <unity.h>

#include <cstring>
#include <vector>

#include "drivers/ir/IrCodec.h"

using namespace hd::ir;

void setUp() {}
void tearDown() {}

// Builds a pulse-distance frame (NEC/Samsung layout) as a demodulating receiver
// reports it: marks ~100 µs long, spaces ~100 µs short.
static std::vector<uint32_t> pulseDistance(uint32_t hdrMark, uint32_t hdrSpace, uint32_t code) {
    std::vector<uint32_t> d = {hdrMark + 80, hdrSpace - 90};
    for (int bit = 0; bit < 32; ++bit) {
        d.push_back(560 + 110);
        d.push_back(((code >> bit) & 1 ? 1690 : 560) - 100);
    }
    d.push_back(560 + 110);
    return d;
}

void test_decode_nec() {
    const auto d = pulseDistance(9000, 4500, 0xF708FB04u);
    Signal s;
    TEST_ASSERT_TRUE(fromCapture(d.data(), d.size(), s));
    TEST_ASSERT_EQUAL(int(Protocol::Nec), int(s.protocol));
    TEST_ASSERT_EQUAL_HEX32(0xF708FB04u, s.code);
    TEST_ASSERT_EQUAL_STRING("NEC 0xF708FB04", describe(s).c_str());
}

void test_decode_samsung_and_reencode() {
    const auto d = pulseDistance(4500, 4500, 0xFD020707u);
    Signal s;
    TEST_ASSERT_TRUE(fromCapture(d.data(), d.size(), s));
    TEST_ASSERT_EQUAL(int(Protocol::Samsung), int(s.protocol));
    TEST_ASSERT_EQUAL_HEX32(0xFD020707u, s.code);

    uint16_t out[kMaxRaw];
    const size_t n = encode(s, out, kMaxRaw);
    TEST_ASSERT_EQUAL_UINT32(67 + 1 + 67, n);  // frame, gap, repeated frame
    TEST_ASSERT_EQUAL_UINT16(4500, out[0]);
    TEST_ASSERT_EQUAL_UINT16(4500, out[68]);
    std::vector<uint32_t> again(out, out + 67);
    Signal s2;
    TEST_ASSERT_TRUE(fromCapture(again.data(), again.size(), s2));
    TEST_ASSERT_EQUAL_HEX32(s.code, s2.code);
}

void test_decode_sony12_and_triple_send() {
    // Sony 12-bit 0xA90 (TV power), LSB first; receiver stretches marks.
    const uint32_t code = 0xA90;
    std::vector<uint32_t> d = {2400 + 90, 600 - 90};
    for (int bit = 0; bit < 12; ++bit) {
        d.push_back(((code >> bit) & 1 ? 1200 : 600) + 90);
        if (bit < 11) d.push_back(600 - 90);
    }
    Signal s;
    TEST_ASSERT_TRUE(fromCapture(d.data(), d.size(), s));
    TEST_ASSERT_EQUAL(int(Protocol::Sony), int(s.protocol));
    TEST_ASSERT_EQUAL_UINT8(12, s.bits);
    TEST_ASSERT_EQUAL_HEX32(code, s.code);
    uint16_t out[kMaxRaw];
    const size_t n = encode(s, out, kMaxRaw);
    TEST_ASSERT_EQUAL_UINT32(3 * 25 + 2, n);  // three frames + two gaps
    TEST_ASSERT_TRUE(out[25] > 15000);         // gap pads the 45 ms frame period
}

void test_unknown_protocol_is_raw() {
    // RC5-like biphase: ~889 µs units.
    std::vector<uint32_t> d;
    for (int i = 0; i < 23; ++i) d.push_back(i % 3 == 0 ? 1778 : 889);
    Signal s;
    TEST_ASSERT_TRUE(fromCapture(d.data(), d.size(), s));
    TEST_ASSERT_EQUAL(int(Protocol::Raw), int(s.protocol));
    TEST_ASSERT_EQUAL_UINT16(23, s.count);
    uint16_t out[kMaxRaw];
    TEST_ASSERT_EQUAL_UINT32(23, encode(s, out, kMaxRaw));
    TEST_ASSERT_EQUAL_UINT16(1778, out[0]);
}

void test_rejects_noise() {
    Signal s;
    const uint32_t glitch[] = {9000, 4500, 40, 560, 560, 560, 560, 560, 560, 560, 560};
    TEST_ASSERT_FALSE(fromCapture(glitch, 11, s));
    const uint32_t tooShort[] = {9000, 4500, 560};
    TEST_ASSERT_FALSE(fromCapture(tooShort, 3, s));
    std::vector<uint32_t> tooLong(kMaxRaw + 5, 600);
    TEST_ASSERT_FALSE(fromCapture(tooLong.data(), tooLong.size(), s));
}

void test_serialize_roundtrip() {
    Signal s;
    const auto d = pulseDistance(9000, 4500, 0x12345678u);
    TEST_ASSERT_TRUE(fromCapture(d.data(), d.size(), s));
    TEST_ASSERT_EQUAL_STRING("NEC:32:12345678", serialize(s).c_str());
    Signal back;
    TEST_ASSERT_TRUE(deserialize("NEC:32:12345678", back));
    TEST_ASSERT_EQUAL(int(Protocol::Nec), int(back.protocol));
    TEST_ASSERT_EQUAL_HEX32(0x12345678u, back.code);

    std::vector<uint32_t> raw;
    for (int i = 0; i < 15; ++i) raw.push_back(700 + i * 10);
    TEST_ASSERT_TRUE(fromCapture(raw.data(), raw.size(), s));
    const std::string text = serialize(s);
    TEST_ASSERT_EQUAL_STRING("RAW:700,710,720", text.substr(0, 15).c_str());
    TEST_ASSERT_TRUE(deserialize(text.c_str(), back));
    TEST_ASSERT_EQUAL_UINT16(15, back.count);
    TEST_ASSERT_EQUAL_UINT16(840, back.raw[14]);

    TEST_ASSERT_FALSE(deserialize("RAW:1,2,x", back));
    TEST_ASSERT_FALSE(deserialize("FOO:32:1", back));
    TEST_ASSERT_FALSE(deserialize("NEC:16:1", back));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_decode_nec);
    RUN_TEST(test_decode_samsung_and_reencode);
    RUN_TEST(test_decode_sony12_and_triple_send);
    RUN_TEST(test_unknown_protocol_is_raw);
    RUN_TEST(test_rejects_noise);
    RUN_TEST(test_serialize_roundtrip);
    return UNITY_END();
}
