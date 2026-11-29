#include "drivers/tuya/TuyaCrypto.h"

#include <mbedtls/aes.h>
#include <mbedtls/base64.h>
#include <mbedtls/md.h>

#include <cstring>

#if defined(ESP_PLATFORM)
#include <esp_random.h>
#else
#include <cstdlib>
#endif

namespace hd {
namespace tuya {
namespace crypto {

namespace {

bool aesEcb(int mode, const uint8_t key[16], const uint8_t* in, size_t len, uint8_t* out) {
    if (len % 16 != 0) return false;
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    int rc = mode == MBEDTLS_AES_ENCRYPT ? mbedtls_aes_setkey_enc(&ctx, key, 128)
                                         : mbedtls_aes_setkey_dec(&ctx, key, 128);
    for (size_t off = 0; rc == 0 && off < len; off += 16) {
        rc = mbedtls_aes_crypt_ecb(&ctx, mode, in + off, out + off);
    }
    mbedtls_aes_free(&ctx);
    return rc == 0;
}

uint32_t crcTable[256];
bool crcTableReady = false;

void buildCrcTable() {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crcTable[i] = c;
    }
    crcTableReady = true;
}

}  // namespace

bool aesEcbEncrypt(const uint8_t key[16], const uint8_t* in, size_t len, Bytes& out, bool pkcs7) {
    size_t padded = len;
    if (pkcs7) {
        padded = (len / 16 + 1) * 16;
    } else if (len % 16 != 0) {
        return false;
    }
    Bytes buf(padded);
    if (len) memcpy(buf.data(), in, len);
    if (pkcs7) {
        uint8_t pad = static_cast<uint8_t>(padded - len);
        memset(buf.data() + len, pad, pad);
    }
    out.resize(padded);
    return aesEcb(MBEDTLS_AES_ENCRYPT, key, buf.data(), padded, out.data());
}

bool aesEcbDecrypt(const uint8_t key[16], const uint8_t* in, size_t len, Bytes& out, bool pkcs7) {
    if (len == 0 || len % 16 != 0) return false;
    out.resize(len);
    if (!aesEcb(MBEDTLS_AES_DECRYPT, key, in, len, out.data())) return false;
    if (pkcs7) {
        uint8_t pad = out.back();
        if (pad == 0 || pad > 16 || pad > len) return false;
        for (size_t i = len - pad; i < len; ++i) {
            if (out[i] != pad) return false;
        }
        out.resize(len - pad);
    }
    return true;
}

bool md5(const uint8_t* in, size_t len, uint8_t out[16]) {
    const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_MD5);
    return info && mbedtls_md(info, in, len, out) == 0;
}

bool hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* in, size_t len, uint8_t out[32]) {
    const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return info && mbedtls_md_hmac(info, key, keyLen, in, len, out) == 0;
}

std::string base64Encode(const uint8_t* in, size_t len) {
    size_t olen = 0;
    std::string out(4 * ((len + 2) / 3) + 1, '\0');
    if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(&out[0]), out.size(), &olen, in, len) != 0) {
        return std::string();
    }
    out.resize(olen);
    return out;
}

bool base64Decode(const char* in, size_t len, Bytes& out) {
    size_t olen = 0;
    out.resize(3 * (len / 4) + 3);
    int rc = mbedtls_base64_decode(out.data(), out.size(), &olen, reinterpret_cast<const unsigned char*>(in), len);
    if (rc != 0) return false;
    out.resize(olen);
    return true;
}

void randomBytes(uint8_t* out, size_t len) {
#if defined(ESP_PLATFORM)
    esp_fill_random(out, len);
#else
    arc4random_buf(out, len);
#endif
}

uint32_t crc32(const uint8_t* data, size_t len) {
    if (!crcTableReady) buildCrcTable();
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) c = crcTable[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::string toHex(const uint8_t* data, size_t len) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    s.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        s.push_back(digits[data[i] >> 4]);
        s.push_back(digits[data[i] & 0xF]);
    }
    return s;
}

}  // namespace crypto
}  // namespace tuya
}  // namespace hd
