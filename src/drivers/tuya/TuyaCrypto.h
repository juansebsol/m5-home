// Home Deck — thin wrappers over mbedTLS primitives used by the Tuya LAN protocol.
//
// No cryptographic primitive is implemented here: AES, MD5, SHA-256/HMAC and
// Base64 all come from mbedTLS (bundled with ESP-IDF; system library on host).
// CRC32 is an integrity checksum, not cryptography, and is implemented locally
// so frame code is identical on every platform.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hd {
namespace tuya {

using Bytes = std::vector<uint8_t>;

namespace crypto {

// AES-128-ECB. With `pkcs7` the plaintext is padded (always at least one byte,
// as Tuya firmware expects) / the padding is validated and removed.
bool aesEcbEncrypt(const uint8_t key[16], const uint8_t* in, size_t len, Bytes& out, bool pkcs7 = true);
bool aesEcbDecrypt(const uint8_t key[16], const uint8_t* in, size_t len, Bytes& out, bool pkcs7 = true);

bool md5(const uint8_t* in, size_t len, uint8_t out[16]);
bool hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* in, size_t len, uint8_t out[32]);

std::string base64Encode(const uint8_t* in, size_t len);
bool base64Decode(const char* in, size_t len, Bytes& out);

// Cryptographically secure random bytes (hardware RNG on ESP32).
void randomBytes(uint8_t* out, size_t len);

// Standard CRC-32 (IEEE 802.3, zlib-compatible).
uint32_t crc32(const uint8_t* data, size_t len);

std::string toHex(const uint8_t* data, size_t len);

}  // namespace crypto
}  // namespace tuya
}  // namespace hd
