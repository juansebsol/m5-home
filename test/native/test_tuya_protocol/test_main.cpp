// Tuya protocol tests: byte-for-byte comparison against frames produced by
// TuyAPI (vectors.h), plus stream reassembly and corruption handling.
#include <unity.h>

#include <cstring>
#include <string>

#include "drivers/tuya/TuyaCrypto.h"
#include "drivers/tuya/TuyaDiscoveryCodec.h"
#include "drivers/tuya/TuyaProtocol.h"
#include "vectors.h"

using namespace hd::tuya;

static const uint8_t* KEY = reinterpret_cast<const uint8_t*>(VEC_KEY);

#define ASSERT_BYTES(expected, actual)                                         \
    do {                                                                       \
        TEST_ASSERT_EQUAL_UINT32(sizeof(expected), (actual).size());           \
        TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, (actual).data(), sizeof(expected)); \
    } while (0)

static Message parseOne(const Codec& c, const uint8_t* frame, size_t len) {
    FrameReader r;
    r.feed(frame, len);
    Message m;
    TEST_ASSERT_EQUAL(int(FrameReader::Result::Frame), int(r.next(c, m)));
    TEST_ASSERT_EQUAL_UINT32(0, r.buffered());
    return m;
}

void setUp() {}
void tearDown() {}

// ------------------------------------------------------------------ crypto

void test_crc32_known_value() {
    TEST_ASSERT_EQUAL_HEX32(VEC_CRC_123456789, crypto::crc32(reinterpret_cast<const uint8_t*>("123456789"), 9));
}

void test_aes_pkcs7_roundtrip_and_full_block_padding() {
    Bytes enc, dec;
    const uint8_t block[16] = {0};
    TEST_ASSERT_TRUE(crypto::aesEcbEncrypt(KEY, block, 16, enc));
    TEST_ASSERT_EQUAL_UINT32(32, enc.size());  // always pads a full block
    TEST_ASSERT_TRUE(crypto::aesEcbDecrypt(KEY, enc.data(), enc.size(), dec));
    TEST_ASSERT_EQUAL_UINT32(16, dec.size());
    TEST_ASSERT_EQUAL_HEX8_ARRAY(block, dec.data(), 16);
}

void test_aes_rejects_bad_padding() {
    Bytes enc, dec;
    const uint8_t data[16] = {1, 2, 3};
    TEST_ASSERT_TRUE(crypto::aesEcbEncrypt(KEY, data, 16, enc, false));
    // Decrypting a raw block with a random last byte must fail PKCS7 validation
    // (unless the last byte happens to be valid padding; data is fixed here).
    TEST_ASSERT_FALSE(crypto::aesEcbDecrypt(KEY, enc.data(), enc.size(), dec, true) && dec.size() == 16);
    TEST_ASSERT_FALSE(crypto::aesEcbDecrypt(KEY, enc.data(), 15, dec));
}

void test_base64_roundtrip() {
    const char* s = "Home Deck!";
    std::string b = crypto::base64Encode(reinterpret_cast<const uint8_t*>(s), strlen(s));
    TEST_ASSERT_EQUAL_STRING("SG9tZSBEZWNrIQ==", b.c_str());
    Bytes out;
    TEST_ASSERT_TRUE(crypto::base64Decode(b.data(), b.size(), out));
    TEST_ASSERT_EQUAL_STRING_LEN(s, out.data(), strlen(s));
}

// ------------------------------------------------------------------ JSON builders

void test_json_builders_match_tuyapi() {
    Dps off;
    off.set(1, DpValue::boolean(false));
    TEST_ASSERT_EQUAL_STRING(VEC31_QUERY_JSON, buildQueryJson(Version::V31, VEC_DEV_ID, VEC_T).c_str());
    TEST_ASSERT_EQUAL_STRING(VEC31_CONTROL_JSON, buildControlJson(Version::V31, VEC_DEV_ID, VEC_T, off).c_str());
    Dps on;
    on.set(1, DpValue::boolean(true));
    TEST_ASSERT_EQUAL_STRING(VEC33_CONTROL_JSON, buildControlJson(Version::V33, VEC_DEV_ID, VEC_T, on).c_str());
    TEST_ASSERT_EQUAL_STRING(VEC34_CONTROL_JSON, buildControlJson(Version::V34, VEC_DEV_ID, VEC_T, on).c_str());
}

void test_dps_json_mixed_types() {
    Dps d;
    d.set(1, DpValue::boolean(true));
    d.set(3, DpValue::integer(255));
    d.set(2, DpValue::string("white"));
    d.set(3, DpValue::integer(128));  // overwrite keeps position
    TEST_ASSERT_EQUAL_STRING("{\"1\":true,\"3\":128,\"2\":\"white\"}", dpsToJson(d).c_str());
}

void test_parse_dps_json_and_34_unwrap() {
    Dps d;
    TEST_ASSERT_TRUE(parseDpsJson(VEC31_STATUS_JSON, d));
    TEST_ASSERT_EQUAL_UINT32(5, d.size());
    TEST_ASSERT_TRUE(d.get(1)->b);
    TEST_ASSERT_EQUAL_STRING("white", d.get(2)->s.c_str());
    TEST_ASSERT_EQUAL_INT32(101, d.get(4)->i);
    TEST_ASSERT_TRUE(parseDpsJson(VEC34_PUSH_JSON, d));
    TEST_ASSERT_FALSE(d.get(1)->b);
    TEST_ASSERT_EQUAL_INT32(2, d.get(3)->i);
    TEST_ASSERT_FALSE(parseDpsJson("json obj data unvalid", d));
}

// ------------------------------------------------------------------ 3.1

void test_v31_encode_query_matches_tuyapi() {
    Codec c(Version::V31, KEY);
    Bytes out;
    TEST_ASSERT_TRUE(c.encode(cmd::DP_QUERY, 1, std::string(VEC31_QUERY_JSON), out));
    ASSERT_BYTES(VEC31_QUERY_FRAME, out);
}

void test_v31_encode_control_matches_tuyapi() {
    Codec c(Version::V31, KEY);
    Bytes out;
    TEST_ASSERT_TRUE(c.encode(cmd::CONTROL, 2, std::string(VEC31_CONTROL_JSON), out));
    ASSERT_BYTES(VEC31_CONTROL_FRAME, out);
}

void test_v31_encode_heartbeat_matches_tuyapi() {
    Codec c(Version::V31, KEY);
    Bytes out;
    TEST_ASSERT_TRUE(c.encode(cmd::HEART_BEAT, 3, nullptr, 0, out));
    ASSERT_BYTES(VEC31_HEARTBEAT_FRAME, out);
}

void test_v31_decode_plain_query_response() {
    Codec c(Version::V31, KEY);
    Message m = parseOne(c, VEC31_QUERY_RESPONSE_FRAME, sizeof(VEC31_QUERY_RESPONSE_FRAME));
    TEST_ASSERT_EQUAL_UINT32(cmd::DP_QUERY, m.cmd);
    TEST_ASSERT_TRUE(m.hasRetcode);
    TEST_ASSERT_EQUAL_UINT32(0, m.retcode);
    std::string json;
    TEST_ASSERT_TRUE(c.decodePayload(m, json));
    TEST_ASSERT_EQUAL_STRING(VEC31_STATUS_JSON, json.c_str());
}

void test_v31_decode_encrypted_push() {
    Codec c(Version::V31, KEY);
    Message m = parseOne(c, VEC31_PUSH_FRAME, sizeof(VEC31_PUSH_FRAME));
    TEST_ASSERT_EQUAL_UINT32(cmd::STATUS, m.cmd);
    std::string json;
    TEST_ASSERT_TRUE(c.decodePayload(m, json));
    TEST_ASSERT_EQUAL_STRING(VEC31_PUSH_JSON, json.c_str());
}

void test_v31_wrong_key_fails_to_decrypt_push() {
    const uint8_t wrong[16] = {'w', 'r', 'o', 'n', 'g', 'k', 'e', 'y', 'w', 'r', 'o', 'n', 'g', 'k', 'e', 'y'};
    Codec c(Version::V31, wrong);
    Message m = parseOne(c, VEC31_PUSH_FRAME, sizeof(VEC31_PUSH_FRAME));
    std::string json;
    bool ok = c.decodePayload(m, json);
    TEST_ASSERT_TRUE(!ok || json != VEC31_PUSH_JSON);
}

void test_v31_control_ack_empty_payload() {
    Codec c(Version::V31, KEY);
    Message m = parseOne(c, VEC31_CONTROL_ACK_FRAME, sizeof(VEC31_CONTROL_ACK_FRAME));
    TEST_ASSERT_EQUAL_UINT32(cmd::CONTROL, m.cmd);
    TEST_ASSERT_EQUAL_UINT32(2, m.seq);
    TEST_ASSERT_EQUAL_UINT32(0, m.payload.size());
}

// ------------------------------------------------------------------ stream reassembly

void test_reader_handles_fragmented_and_coalesced_frames() {
    Codec c(Version::V31, KEY);
    Bytes stream;
    stream.insert(stream.end(), {0xde, 0xad});  // leading garbage
    stream.insert(stream.end(), VEC31_QUERY_RESPONSE_FRAME, VEC31_QUERY_RESPONSE_FRAME + sizeof(VEC31_QUERY_RESPONSE_FRAME));
    stream.insert(stream.end(), VEC31_PUSH_FRAME, VEC31_PUSH_FRAME + sizeof(VEC31_PUSH_FRAME));
    stream.insert(stream.end(), VEC31_CONTROL_ACK_FRAME, VEC31_CONTROL_ACK_FRAME + sizeof(VEC31_CONTROL_ACK_FRAME));

    // Feed in awkward 7-byte chunks.
    FrameReader r;
    Message m;
    uint32_t cmds[3];
    int got = 0;
    for (size_t off = 0; off < stream.size(); off += 7) {
        r.feed(stream.data() + off, std::min<size_t>(7, stream.size() - off));
        while (r.next(c, m) == FrameReader::Result::Frame) cmds[got++] = m.cmd;
    }
    TEST_ASSERT_EQUAL_INT(3, got);
    TEST_ASSERT_EQUAL_UINT32(cmd::DP_QUERY, cmds[0]);
    TEST_ASSERT_EQUAL_UINT32(cmd::STATUS, cmds[1]);
    TEST_ASSERT_EQUAL_UINT32(cmd::CONTROL, cmds[2]);
    TEST_ASSERT_EQUAL_UINT32(0, r.buffered());
}

void test_reader_rejects_bad_crc_then_recovers() {
    Codec c(Version::V31, KEY);
    Bytes bad(VEC31_PUSH_FRAME, VEC31_PUSH_FRAME + sizeof(VEC31_PUSH_FRAME));
    bad[30] ^= 0x01;
    FrameReader r;
    r.feed(bad.data(), bad.size());
    r.feed(VEC31_CONTROL_ACK_FRAME, sizeof(VEC31_CONTROL_ACK_FRAME));
    Message m;
    TEST_ASSERT_EQUAL(int(FrameReader::Result::Corrupt), int(r.next(c, m)));
    TEST_ASSERT_EQUAL(int(FrameReader::Result::Frame), int(r.next(c, m)));
    TEST_ASSERT_EQUAL_UINT32(cmd::CONTROL, m.cmd);
}

void test_reader_rejects_oversized_length() {
    Codec c(Version::V31, KEY);
    uint8_t hdr[16] = {0, 0, 0x55, 0xaa, 0, 0, 0, 1, 0, 0, 0, 8, 0x7f, 0xff, 0xff, 0xff};
    FrameReader r;
    r.feed(hdr, sizeof(hdr));
    Message m;
    TEST_ASSERT_EQUAL(int(FrameReader::Result::Corrupt), int(r.next(c, m)));
    TEST_ASSERT_EQUAL(int(FrameReader::Result::NeedMore), int(r.next(c, m)));
}

void test_reader_waits_for_partial_frame() {
    Codec c(Version::V31, KEY);
    FrameReader r;
    r.feed(VEC31_PUSH_FRAME, sizeof(VEC31_PUSH_FRAME) - 1);
    Message m;
    TEST_ASSERT_EQUAL(int(FrameReader::Result::NeedMore), int(r.next(c, m)));
    r.feed(VEC31_PUSH_FRAME + sizeof(VEC31_PUSH_FRAME) - 1, 1);
    TEST_ASSERT_EQUAL(int(FrameReader::Result::Frame), int(r.next(c, m)));
}

// ------------------------------------------------------------------ 3.3

void test_v33_encode_matches_tuyapi() {
    Codec c(Version::V33, KEY);
    Bytes out;
    TEST_ASSERT_TRUE(c.encode(cmd::DP_QUERY, 1, std::string(VEC31_QUERY_JSON), out));
    ASSERT_BYTES(VEC33_QUERY_FRAME, out);
    TEST_ASSERT_TRUE(c.encode(cmd::CONTROL, 2, std::string(VEC33_CONTROL_JSON), out));
    ASSERT_BYTES(VEC33_CONTROL_FRAME, out);
}

void test_v33_decode_push_and_query_response() {
    Codec c(Version::V33, KEY);
    std::string json;
    Message m = parseOne(c, VEC33_PUSH_FRAME, sizeof(VEC33_PUSH_FRAME));
    TEST_ASSERT_TRUE(c.decodePayload(m, json));
    TEST_ASSERT_EQUAL_STRING(VEC33_PUSH_JSON, json.c_str());
    m = parseOne(c, VEC33_QUERY_RESPONSE_FRAME, sizeof(VEC33_QUERY_RESPONSE_FRAME));
    TEST_ASSERT_TRUE(c.decodePayload(m, json));
    TEST_ASSERT_EQUAL_STRING(VEC33_PUSH_JSON, json.c_str());
}

// ------------------------------------------------------------------ 3.4

void test_v34_negotiation_and_control_match_tuyapi() {
    Codec c(Version::V34, KEY);
    Bytes out;
    TEST_ASSERT_TRUE(c.encode(cmd::SESS_KEY_NEG_START, 1, VEC34_LOCAL_NONCE, 16, out));
    ASSERT_BYTES(VEC34_NEG_START_FRAME, out);

    // Device response, HMAC'd and encrypted with the local key.
    Message m = parseOne(c, VEC34_NEG_RESPONSE_FRAME, sizeof(VEC34_NEG_RESPONSE_FRAME));
    TEST_ASSERT_EQUAL_UINT32(cmd::SESS_KEY_NEG_RES, m.cmd);
    Bytes plain;
    TEST_ASSERT_TRUE(c.decodePayloadBytes(m, plain));
    TEST_ASSERT_EQUAL_UINT32(48, plain.size());
    TEST_ASSERT_EQUAL_HEX8_ARRAY(VEC34_REMOTE_NONCE, plain.data(), 16);
    uint8_t mac[32];
    TEST_ASSERT_TRUE(crypto::hmacSha256(KEY, 16, VEC34_LOCAL_NONCE, 16, mac));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(mac, plain.data() + 16, 32);

    // Finish message: HMAC(localKey, remoteNonce)
    TEST_ASSERT_TRUE(crypto::hmacSha256(KEY, 16, VEC34_REMOTE_NONCE, 16, mac));
    TEST_ASSERT_TRUE(c.encode(cmd::SESS_KEY_NEG_FINISH, 2, mac, 32, out));
    ASSERT_BYTES(VEC34_NEG_FINISH_FRAME, out);

    // Session key = AES-ECB(localKey, local XOR remote)
    uint8_t x[16];
    for (int i = 0; i < 16; ++i) x[i] = VEC34_LOCAL_NONCE[i] ^ VEC34_REMOTE_NONCE[i];
    Bytes sk;
    TEST_ASSERT_TRUE(crypto::aesEcbEncrypt(KEY, x, 16, sk, false));
    ASSERT_BYTES(VEC34_SESSION_KEY, sk);
    c.setSessionKey(sk.data());

    TEST_ASSERT_TRUE(c.encode(cmd::CONTROL_NEW, 3, std::string(VEC34_CONTROL_JSON), out));
    ASSERT_BYTES(VEC34_CONTROL_FRAME, out);
    TEST_ASSERT_TRUE(c.encode(cmd::DP_QUERY_NEW, 4, std::string(VEC31_QUERY_JSON), out));
    ASSERT_BYTES(VEC34_QUERY_FRAME, out);
    TEST_ASSERT_TRUE(c.encode(cmd::HEART_BEAT, 5, nullptr, 0, out));
    ASSERT_BYTES(VEC34_HEARTBEAT_FRAME, out);

    std::string json;
    m = parseOne(c, VEC34_PUSH_FRAME, sizeof(VEC34_PUSH_FRAME));
    TEST_ASSERT_TRUE(c.decodePayload(m, json));
    TEST_ASSERT_EQUAL_STRING(VEC34_PUSH_JSON, json.c_str());
}

void test_v34_rejects_hmac_with_wrong_key() {
    const uint8_t wrong[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
    Codec c(Version::V34, wrong);
    FrameReader r;
    r.feed(VEC34_NEG_RESPONSE_FRAME, sizeof(VEC34_NEG_RESPONSE_FRAME));
    Message m;
    TEST_ASSERT_EQUAL(int(FrameReader::Result::Corrupt), int(r.next(c, m)));
}

// ------------------------------------------------------------------ discovery

void test_discovery_beacons_all_ports() {
    BeaconInfo b;
    TEST_ASSERT_TRUE(decodeBeacon(VEC_BEACON_6666, sizeof(VEC_BEACON_6666), b));
    TEST_ASSERT_EQUAL_STRING(VEC_DEV_ID, b.gwId);
    TEST_ASSERT_EQUAL_STRING("192.0.2.44", b.ip);
    TEST_ASSERT_EQUAL_STRING("3.1", b.version);
    TEST_ASSERT_TRUE(decodeBeacon(VEC_BEACON_6667, sizeof(VEC_BEACON_6667), b));
    TEST_ASSERT_EQUAL_STRING("3.4", b.version);
    TEST_ASSERT_EQUAL_STRING("synthProductKey1", b.productKey);
    TEST_ASSERT_TRUE(decodeBeacon(VEC_BEACON_7000, sizeof(VEC_BEACON_7000), b));
    TEST_ASSERT_EQUAL_STRING("3.5", b.version);
}

void test_discovery_rejects_tampered_beacon() {
    BeaconInfo b;
    uint8_t bad[sizeof(VEC_BEACON_7000)];
    memcpy(bad, VEC_BEACON_7000, sizeof(bad));
    bad[40] ^= 0x80;  // GCM tag check must fail
    TEST_ASSERT_FALSE(decodeBeacon(bad, sizeof(bad), b));
    TEST_ASSERT_FALSE(decodeBeacon(VEC_BEACON_6667, 10, b));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_discovery_beacons_all_ports);
    RUN_TEST(test_discovery_rejects_tampered_beacon);
    RUN_TEST(test_crc32_known_value);
    RUN_TEST(test_aes_pkcs7_roundtrip_and_full_block_padding);
    RUN_TEST(test_aes_rejects_bad_padding);
    RUN_TEST(test_base64_roundtrip);
    RUN_TEST(test_json_builders_match_tuyapi);
    RUN_TEST(test_dps_json_mixed_types);
    RUN_TEST(test_parse_dps_json_and_34_unwrap);
    RUN_TEST(test_v31_encode_query_matches_tuyapi);
    RUN_TEST(test_v31_encode_control_matches_tuyapi);
    RUN_TEST(test_v31_encode_heartbeat_matches_tuyapi);
    RUN_TEST(test_v31_decode_plain_query_response);
    RUN_TEST(test_v31_decode_encrypted_push);
    RUN_TEST(test_v31_wrong_key_fails_to_decrypt_push);
    RUN_TEST(test_v31_control_ack_empty_payload);
    RUN_TEST(test_reader_handles_fragmented_and_coalesced_frames);
    RUN_TEST(test_reader_rejects_bad_crc_then_recovers);
    RUN_TEST(test_reader_rejects_oversized_length);
    RUN_TEST(test_reader_waits_for_partial_frame);
    RUN_TEST(test_v33_encode_matches_tuyapi);
    RUN_TEST(test_v33_decode_push_and_query_response);
    RUN_TEST(test_v34_negotiation_and_control_match_tuyapi);
    RUN_TEST(test_v34_rejects_hmac_with_wrong_key);
    return UNITY_END();
}
