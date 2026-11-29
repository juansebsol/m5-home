// Home Deck — Tuya LAN protocol framing and payload encryption.
//
// Implements the 0x55AA frame format used by protocol 3.1, 3.3 and 3.4,
// matching the behaviour of TuyAPI and TinyTuya (see docs/tuya-protocol.md).
// Pure C++: no Arduino or network dependencies, so it is unit-tested on host.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "drivers/tuya/TuyaCrypto.h"

namespace hd {
namespace tuya {

enum class Version : uint8_t { V31, V33, V34, V35, Unknown };

Version parseVersion(const char* s);
const char* versionString(Version v);
// Versions this firmware can talk to.
bool versionSupported(Version v);

namespace cmd {
constexpr uint32_t UDP = 0x00;
constexpr uint32_t SESS_KEY_NEG_START = 0x03;
constexpr uint32_t SESS_KEY_NEG_RES = 0x04;
constexpr uint32_t SESS_KEY_NEG_FINISH = 0x05;
constexpr uint32_t CONTROL = 0x07;
constexpr uint32_t STATUS = 0x08;
constexpr uint32_t HEART_BEAT = 0x09;
constexpr uint32_t DP_QUERY = 0x0A;
constexpr uint32_t CONTROL_NEW = 0x0D;
constexpr uint32_t DP_QUERY_NEW = 0x10;
constexpr uint32_t DP_REFRESH = 0x12;
constexpr uint32_t UDP_NEW = 0x13;
constexpr uint32_t BOARDCAST_LPV34 = 0x23;
}  // namespace cmd

constexpr uint32_t kPrefix55AA = 0x000055AA;
constexpr uint32_t kSuffix55AA = 0x0000AA55;
constexpr uint32_t kPrefix6699 = 0x00006699;
constexpr size_t kMaxFrameSize = 4096;

// A validated frame received from a device. `payload` is still encrypted.
struct Message {
    uint32_t seq = 0;
    uint32_t cmd = 0;
    uint32_t retcode = 0;
    bool hasRetcode = false;
    Bytes payload;
};

// Per-connection encoder/decoder. Holds the device local key and, for 3.4,
// the negotiated session key.
class Codec {
public:
    Codec();
    Codec(Version v, const uint8_t localKey[16]);

    void configure(Version v, const uint8_t localKey[16]);
    void setSessionKey(const uint8_t key[16]);
    void clearSessionKey();
    bool hasSessionKey() const { return hasSession_; }

    Version version() const { return version_; }
    const uint8_t* localKey() const { return localKey_; }
    // Key used for payload encryption and frame HMAC right now.
    const uint8_t* activeKey() const { return hasSession_ ? sessionKey_ : localKey_; }
    // Size of the trailer after the payload (CRC/HMAC + suffix).
    size_t trailerSize() const { return version_ == Version::V34 ? 36 : 8; }

    // Builds a complete client->device frame.
    bool encode(uint32_t command, uint32_t seq, const uint8_t* data, size_t len, Bytes& out) const;
    bool encode(uint32_t command, uint32_t seq, const std::string& data, Bytes& out) const {
        return encode(command, seq, reinterpret_cast<const uint8_t*>(data.data()), data.size(), out);
    }

    // Decrypts/unwraps a received payload into plaintext (usually JSON).
    // Returns false when the payload cannot be decrypted with the current key.
    bool decodePayload(const Message& msg, std::string& out) const;
    bool decodePayloadBytes(const Message& msg, Bytes& out) const;

private:
    Version version_ = Version::Unknown;
    uint8_t localKey_[16] = {};
    uint8_t sessionKey_[16] = {};
    bool hasSession_ = false;
};

// Reassembles frames from a TCP byte stream: tolerates partial reads, several
// frames per read and leading garbage. Validates length, suffix, CRC/HMAC.
class FrameReader {
public:
    enum class Result { NeedMore, Frame, Corrupt };

    void feed(const uint8_t* data, size_t len);
    // Pops the next complete frame. `Corrupt` means one frame was discarded
    // (bad checksum or length); call again to continue.
    Result next(const Codec& codec, Message& out);
    void reset() { buf_.clear(); }
    size_t buffered() const { return buf_.size(); }

private:
    Bytes buf_;
};

// ---------- JSON payload builders (deterministic key order) ----------

// A single datapoint value as carried in Tuya "dps" objects.
struct DpValue {
    enum class Type : uint8_t { None, Bool, Int, String };
    Type type = Type::None;
    bool b = false;
    int32_t i = 0;
    std::string s;

    static DpValue boolean(bool v) { DpValue d; d.type = Type::Bool; d.b = v; return d; }
    static DpValue integer(int32_t v) { DpValue d; d.type = Type::Int; d.i = v; return d; }
    static DpValue string(const std::string& v) { DpValue d; d.type = Type::String; d.s = v; return d; }
    bool operator==(const DpValue& o) const {
        return type == o.type && b == o.b && i == o.i && s == o.s;
    }
};

struct DpEntry {
    uint16_t id;
    DpValue value;
};

// Small ordered list of datapoints (devices rarely expose more than ~20).
class Dps {
public:
    void set(uint16_t id, const DpValue& v);
    const DpValue* get(uint16_t id) const;
    bool empty() const { return count_ == 0; }
    size_t size() const { return count_; }
    const DpEntry& at(size_t i) const { return entries_[i]; }
    void clear() { count_ = 0; }
    void merge(const Dps& other);
    static constexpr size_t kMax = 32;

private:
    DpEntry entries_[kMax];
    size_t count_ = 0;
};

std::string jsonEscape(const std::string& s);
std::string dpsToJson(const Dps& dps);
std::string buildQueryJson(Version v, const std::string& devId, uint32_t t);
std::string buildControlJson(Version v, const std::string& devId, uint32_t t, const Dps& dps);
// Extracts "dps" (or "data.dps" for 3.4+) from a JSON payload.
bool parseDpsJson(const std::string& json, Dps& out);

// Command used for status queries / control for a given version.
uint32_t queryCommand(Version v);
uint32_t controlCommand(Version v);

}  // namespace tuya
}  // namespace hd
