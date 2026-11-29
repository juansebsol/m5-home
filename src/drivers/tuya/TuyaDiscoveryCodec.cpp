#include "drivers/tuya/TuyaDiscoveryCodec.h"

#include <ArduinoJson.h>
#include <mbedtls/gcm.h>

#include <cstdio>
#include <cstring>

#include "drivers/tuya/TuyaCrypto.h"

namespace hd {
namespace tuya {

namespace {

inline uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

const uint8_t* udpKey() {
    static uint8_t key[16];
    static bool ready = false;
    if (!ready) {
        static const char seed[] = "yGAdlopoPVldABfn";
        crypto::md5(reinterpret_cast<const uint8_t*>(seed), sizeof(seed) - 1, key);
        ready = true;
    }
    return key;
}

bool parseJson(const uint8_t* json, size_t len, BeaconInfo& out) {
    JsonDocument doc;
    if (deserializeJson(doc, reinterpret_cast<const char*>(json), len)) return false;
    const char* id = doc["gwId"] | "";
    if (!*id) return false;
    snprintf(out.gwId, sizeof(out.gwId), "%s", id);
    snprintf(out.ip, sizeof(out.ip), "%s", doc["ip"] | "");
    snprintf(out.version, sizeof(out.version), "%s", doc["version"] | "");
    snprintf(out.productKey, sizeof(out.productKey), "%s", doc["productKey"] | "");
    return true;
}

bool decode55AA(const uint8_t* d, size_t len, BeaconInfo& out) {
    if (len < 28) return false;
    const size_t total = 16 + size_t(be32(d + 12));
    if (total > len || total < 24) return false;
    size_t start = (be32(d + 16) & 0xFFFFFF00u) == 0 ? 20 : 16;
    if (start > total - 8) return false;
    const uint8_t* p = d + start;
    const size_t n = total - 8 - start;
    if (n && p[0] == '{') return parseJson(p, n, out);
    Bytes plain;
    if (!crypto::aesEcbDecrypt(udpKey(), p, n, plain)) return false;
    return parseJson(plain.data(), plain.size(), out);
}

bool decode6699(const uint8_t* d, size_t len, BeaconInfo& out) {
    if (len < 18 + 12 + 16 + 4) return false;
    const size_t bodyLen = be32(d + 14);
    if (18 + bodyLen > len || bodyLen < 28) return false;
    const uint8_t* iv = d + 18;
    const uint8_t* ct = d + 30;
    const size_t ctLen = bodyLen - 28;
    const uint8_t* tag = d + 18 + bodyLen - 16;
    Bytes plain(ctLen);
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, udpKey(), 128);
    if (rc == 0) rc = mbedtls_gcm_auth_decrypt(&gcm, ctLen, iv, 12, d + 4, 14, tag, 16, ct, plain.data());
    mbedtls_gcm_free(&gcm);
    if (rc != 0) return false;
    size_t off = (!plain.empty() && plain[0] != '{' && plain.size() > 4) ? 4 : 0;  // return code
    return parseJson(plain.data() + off, plain.size() - off, out);
}

}  // namespace

bool decodeBeacon(const uint8_t* data, size_t len, BeaconInfo& out) {
    if (len < 4) return false;
    const uint32_t prefix = be32(data);
    if (prefix == 0x000055AA) return decode55AA(data, len, out);
    if (prefix == 0x00006699) return decode6699(data, len, out);
    return false;
}

}  // namespace tuya
}  // namespace hd
