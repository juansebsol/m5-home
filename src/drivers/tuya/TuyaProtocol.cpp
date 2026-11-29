#include "drivers/tuya/TuyaProtocol.h"

#include <ArduinoJson.h>

#include <cstdio>
#include <cstring>

namespace hd {
namespace tuya {

namespace {

inline uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

inline void putBe32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
}

bool startsWith(const Bytes& b, const char* s) {
    size_t n = strlen(s);
    return b.size() >= n && memcmp(b.data(), s, n) == 0;
}

// Commands sent without the "3.x" + 12 zero-byte protocol header.
bool noHeaderCommand(uint32_t c) {
    switch (c) {
        case cmd::DP_QUERY:
        case cmd::DP_QUERY_NEW:
        case cmd::DP_REFRESH:
        case cmd::HEART_BEAT:
        case cmd::SESS_KEY_NEG_START:
        case cmd::SESS_KEY_NEG_RES:
        case cmd::SESS_KEY_NEG_FINISH:
            return true;
        default:
            return false;
    }
}

void appendVersionHeader(Bytes& out, Version v) {
    const char* vs = versionString(v);
    out.insert(out.end(), vs, vs + 3);
    out.insert(out.end(), 12, 0);
}

}  // namespace

Version parseVersion(const char* s) {
    if (!s) return Version::Unknown;
    if (!strcmp(s, "3.1")) return Version::V31;
    if (!strcmp(s, "3.3")) return Version::V33;
    if (!strcmp(s, "3.4")) return Version::V34;
    if (!strcmp(s, "3.5")) return Version::V35;
    return Version::Unknown;
}

const char* versionString(Version v) {
    switch (v) {
        case Version::V31: return "3.1";
        case Version::V33: return "3.3";
        case Version::V34: return "3.4";
        case Version::V35: return "3.5";
        default: return "?";
    }
}

bool versionSupported(Version v) {
    return v == Version::V31 || v == Version::V33 || v == Version::V34;
}

uint32_t queryCommand(Version v) { return v == Version::V34 ? cmd::DP_QUERY_NEW : cmd::DP_QUERY; }
uint32_t controlCommand(Version v) { return v == Version::V34 ? cmd::CONTROL_NEW : cmd::CONTROL; }

// ---------------------------------------------------------------- Codec

Codec::Codec() = default;

Codec::Codec(Version v, const uint8_t localKey[16]) { configure(v, localKey); }

void Codec::configure(Version v, const uint8_t localKey[16]) {
    version_ = v;
    memcpy(localKey_, localKey, 16);
    clearSessionKey();
}

void Codec::setSessionKey(const uint8_t key[16]) {
    memcpy(sessionKey_, key, 16);
    hasSession_ = true;
}

void Codec::clearSessionKey() {
    memset(sessionKey_, 0, sizeof(sessionKey_));
    hasSession_ = false;
}

bool Codec::encode(uint32_t command, uint32_t seq, const uint8_t* data, size_t len, Bytes& out) const {
    Bytes payload;
    switch (version_) {
        case Version::V31: {
            if (command == cmd::CONTROL || command == cmd::CONTROL_NEW) {
                // "3.1" + md5("data=<b64>||lpv=3.1||<key>")[8:24] + base64(AES-ECB(json))
                Bytes enc;
                if (!crypto::aesEcbEncrypt(localKey_, data, len, enc)) return false;
                std::string b64 = crypto::base64Encode(enc.data(), enc.size());
                std::string sig = "data=" + b64 + "||lpv=3.1||" + std::string(reinterpret_cast<const char*>(localKey_), 16);
                uint8_t digest[16];
                if (!crypto::md5(reinterpret_cast<const uint8_t*>(sig.data()), sig.size(), digest)) return false;
                std::string hex = crypto::toHex(digest, 16).substr(8, 16);
                payload.reserve(3 + 16 + b64.size());
                payload.insert(payload.end(), {'3', '.', '1'});
                payload.insert(payload.end(), hex.begin(), hex.end());
                payload.insert(payload.end(), b64.begin(), b64.end());
            } else {
                payload.assign(data, data + len);
            }
            break;
        }
        case Version::V33: {
            Bytes enc;
            if (!crypto::aesEcbEncrypt(localKey_, data, len, enc)) return false;
            if (!noHeaderCommand(command)) appendVersionHeader(payload, version_);
            payload.insert(payload.end(), enc.begin(), enc.end());
            break;
        }
        case Version::V34: {
            Bytes plain;
            if (!noHeaderCommand(command)) appendVersionHeader(plain, version_);
            plain.insert(plain.end(), data, data + len);
            if (!crypto::aesEcbEncrypt(activeKey(), plain.data(), plain.size(), payload)) return false;
            break;
        }
        default:
            return false;
    }

    const size_t trailer = trailerSize();
    out.assign(16 + payload.size() + trailer, 0);
    putBe32(&out[0], kPrefix55AA);
    putBe32(&out[4], seq);
    putBe32(&out[8], command);
    putBe32(&out[12], uint32_t(payload.size() + trailer));
    if (!payload.empty()) memcpy(&out[16], payload.data(), payload.size());
    const size_t signedLen = 16 + payload.size();
    if (version_ == Version::V34) {
        if (!crypto::hmacSha256(activeKey(), 16, out.data(), signedLen, &out[signedLen])) return false;
    } else {
        putBe32(&out[signedLen], crypto::crc32(out.data(), signedLen));
    }
    putBe32(&out[out.size() - 4], kSuffix55AA);
    return true;
}

bool Codec::decodePayloadBytes(const Message& msg, Bytes& out) const {
    const Bytes& p = msg.payload;
    out.clear();
    if (p.empty()) return true;

    switch (version_) {
        case Version::V31: {
            if (p[0] == '{') {
                out = p;
                return true;
            }
            if (startsWith(p, "3.1") && p.size() > 19) {
                Bytes enc;
                if (!crypto::base64Decode(reinterpret_cast<const char*>(p.data() + 19), p.size() - 19, enc)) return false;
                return crypto::aesEcbDecrypt(localKey_, enc.data(), enc.size(), out);
            }
            if (p.size() % 16 == 0 && crypto::aesEcbDecrypt(localKey_, p.data(), p.size(), out)) return true;
            out = p;  // plaintext status/error string
            return true;
        }
        case Version::V33: {
            size_t off = (startsWith(p, "3.3") || startsWith(p, "3.2")) ? 15 : 0;
            if (p.size() > off && (p.size() - off) % 16 == 0 &&
                crypto::aesEcbDecrypt(localKey_, p.data() + off, p.size() - off, out)) {
                return true;
            }
            if (off == 0) {
                out = p;  // some firmware answers errors in plaintext
                return true;
            }
            return false;
        }
        case Version::V34: {
            if (!crypto::aesEcbDecrypt(activeKey(), p.data(), p.size(), out)) return false;
            if (startsWith(out, "3.4")) out.erase(out.begin(), out.begin() + std::min<size_t>(15, out.size()));
            return true;
        }
        default:
            return false;
    }
}

bool Codec::decodePayload(const Message& msg, std::string& out) const {
    Bytes b;
    if (!decodePayloadBytes(msg, b)) return false;
    out.assign(reinterpret_cast<const char*>(b.data()), b.size());
    return true;
}

// ---------------------------------------------------------------- FrameReader

void FrameReader::feed(const uint8_t* data, size_t len) {
    // Bound memory: a well-behaved device never needs more than two frames buffered.
    if (buf_.size() + len > 2 * kMaxFrameSize) buf_.clear();
    buf_.insert(buf_.end(), data, data + len);
}

FrameReader::Result FrameReader::next(const Codec& codec, Message& out) {
    // Resynchronise on the prefix.
    size_t start = 0;
    while (start + 4 <= buf_.size() && be32(&buf_[start]) != kPrefix55AA) ++start;
    if (start > 0) {
        buf_.erase(buf_.begin(), buf_.begin() + std::min(start, buf_.size()));
    }
    if (buf_.size() < 16) return Result::NeedMore;

    const uint32_t len = be32(&buf_[12]);
    const size_t trailer = codec.trailerSize();
    if (len < trailer || 16 + size_t(len) > kMaxFrameSize) {
        buf_.erase(buf_.begin(), buf_.begin() + 4);  // skip this prefix, try to resync
        return Result::Corrupt;
    }
    const size_t total = 16 + len;
    if (buf_.size() < total) return Result::NeedMore;

    bool ok = be32(&buf_[total - 4]) == kSuffix55AA;
    const size_t signedLen = total - trailer;
    if (ok) {
        if (codec.version() == Version::V34) {
            uint8_t mac[32];
            ok = crypto::hmacSha256(codec.activeKey(), 16, buf_.data(), signedLen, mac) &&
                 memcmp(mac, &buf_[signedLen], 32) == 0;
        } else {
            ok = crypto::crc32(buf_.data(), signedLen) == be32(&buf_[signedLen]);
        }
    }
    if (!ok) {
        buf_.erase(buf_.begin(), buf_.begin() + total);
        return Result::Corrupt;
    }

    out.seq = be32(&buf_[4]);
    out.cmd = be32(&buf_[8]);
    size_t payloadStart = 16;
    out.hasRetcode = false;
    out.retcode = 0;
    // Device->client frames carry a 4-byte return code; heuristically detected
    // the same way TuyAPI/TinyTuya do (small integer in the first word).
    if (signedLen >= 20 && (be32(&buf_[16]) & 0xFFFFFF00u) == 0) {
        out.hasRetcode = true;
        out.retcode = be32(&buf_[16]);
        payloadStart = 20;
    }
    out.payload.assign(buf_.begin() + payloadStart, buf_.begin() + signedLen);
    buf_.erase(buf_.begin(), buf_.begin() + total);
    return Result::Frame;
}

// ---------------------------------------------------------------- Dps / JSON

void Dps::set(uint16_t id, const DpValue& v) {
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].id == id) {
            entries_[i].value = v;
            return;
        }
    }
    if (count_ < kMax) entries_[count_++] = DpEntry{id, v};
}

const DpValue* Dps::get(uint16_t id) const {
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].id == id) return &entries_[i].value;
    }
    return nullptr;
}

void Dps::merge(const Dps& other) {
    for (size_t i = 0; i < other.count_; ++i) set(other.entries_[i].id, other.entries_[i].value);
}

std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 2);
    for (char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char b[8];
                    snprintf(b, sizeof(b), "\\u%04x", c);
                    o += b;
                } else {
                    o += c;
                }
        }
    }
    return o;
}

std::string dpsToJson(const Dps& dps) {
    std::string o = "{";
    for (size_t i = 0; i < dps.size(); ++i) {
        const DpEntry& e = dps.at(i);
        if (i) o += ",";
        o += "\"" + std::to_string(e.id) + "\":";
        switch (e.value.type) {
            case DpValue::Type::Bool: o += e.value.b ? "true" : "false"; break;
            case DpValue::Type::Int: o += std::to_string(e.value.i); break;
            case DpValue::Type::String: o += "\"" + jsonEscape(e.value.s) + "\""; break;
            default: o += "null";
        }
    }
    return o + "}";
}

std::string buildQueryJson(Version, const std::string& devId, uint32_t t) {
    const std::string id = jsonEscape(devId);
    return "{\"gwId\":\"" + id + "\",\"devId\":\"" + id + "\",\"t\":\"" + std::to_string(t) +
           "\",\"dps\":{},\"uid\":\"" + id + "\"}";
}

std::string buildControlJson(Version v, const std::string& devId, uint32_t t, const Dps& dps) {
    const std::string id = jsonEscape(devId);
    if (v == Version::V34 || v == Version::V35) {
        return "{\"data\":{\"ctype\":0,\"devId\":\"" + id + "\",\"gwId\":\"" + id + "\",\"uid\":\"\",\"dps\":" +
               dpsToJson(dps) + "},\"protocol\":5,\"t\":" + std::to_string(t) + "}";
    }
    return "{\"devId\":\"" + id + "\",\"gwId\":\"" + id + "\",\"uid\":\"\",\"t\":" + std::to_string(t) +
           ",\"dps\":" + dpsToJson(dps) + "}";
}

bool parseDpsJson(const std::string& json, Dps& out) {
    out.clear();
    JsonDocument doc;
    if (deserializeJson(doc, json)) return false;
    JsonObject dps = doc["dps"].as<JsonObject>();
    if (dps.isNull()) dps = doc["data"]["dps"].as<JsonObject>();
    if (dps.isNull()) return false;
    for (JsonPair kv : dps) {
        int id = atoi(kv.key().c_str());
        if (id <= 0 || id > 65535) continue;
        JsonVariant v = kv.value();
        if (v.is<bool>()) {
            out.set(uint16_t(id), DpValue::boolean(v.as<bool>()));
        } else if (v.is<int32_t>()) {
            out.set(uint16_t(id), DpValue::integer(v.as<int32_t>()));
        } else if (v.is<const char*>()) {
            out.set(uint16_t(id), DpValue::string(v.as<const char*>()));
        }
    }
    return true;
}

}  // namespace tuya
}  // namespace hd
