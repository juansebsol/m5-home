#include "cloud/SmartLifeImport.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_heap_caps.h>
#include <mbedtls/gcm.h>
#include <mbedtls/platform.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include "core/Log.h"
#include "drivers/tuya/TuyaCrypto.h"

namespace hd {

using tuya::Bytes;
namespace crypto = tuya::crypto;

namespace {

// Published in Home Assistant's tuya integration (const.py); see header note.
constexpr const char* kClientId = "HA_3y9q4ak7g4ephrvke";
constexpr const char* kSchema = "haauthorize";
constexpr const char* kLoginHost = "https://apigw.iotbing.com";
constexpr uint32_t kScanTimeoutMs = 4 * 60 * 1000;

struct Token {
    std::string endpoint, terminalId, accessToken, refreshToken, uid;
};

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char ch : s) {
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            o += char(ch);
        } else {
            o += '%';
            o += hex[ch >> 4];
            o += hex[ch & 15];
        }
    }
    return o;
}

std::string hmacHex(const std::string& key, const std::string& msg) {
    uint8_t mac[32];
    crypto::hmacSha256(reinterpret_cast<const uint8_t*>(key.data()), key.size(),
                       reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), mac);
    return crypto::toHex(mac, 32);
}

std::string md5Hex(const std::string& s) {
    uint8_t d[16];
    crypto::md5(reinterpret_cast<const uint8_t*>(s.data()), s.size(), d);
    return crypto::toHex(d, 16);
}

std::string uuid4() {
    uint8_t b[16];
    crypto::randomBytes(b, 16);
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    std::string h = crypto::toHex(b, 16);
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

// AES-128-GCM where the key is the 16 ASCII characters of `secret`.
std::string gcmEncrypt(const std::string& plain, const std::string& secret) {
    static const char* alphabet = "ABCDEFGHJKMNPQRSTWXYZabcdefhijkmnprstwxyz2345678";
    uint8_t rnd[12];
    char nonce[12];
    crypto::randomBytes(rnd, 12);
    for (int i = 0; i < 12; ++i) nonce[i] = alphabet[rnd[i] % 48];
    Bytes out(plain.size() + 16);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, reinterpret_cast<const uint8_t*>(secret.data()), 128);
    mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, plain.size(), reinterpret_cast<const uint8_t*>(nonce), 12,
                              nullptr, 0, reinterpret_cast<const uint8_t*>(plain.data()), out.data(), 16,
                              out.data() + plain.size());
    mbedtls_gcm_free(&g);
    return crypto::base64Encode(reinterpret_cast<const uint8_t*>(nonce), 12) +
           crypto::base64Encode(out.data(), out.size());
}

bool gcmDecrypt(const std::string& b64, const std::string& secret, std::string& out) {
    Bytes raw;
    if (!crypto::base64Decode(b64.data(), b64.size(), raw) || raw.size() < 12 + 16) return false;
    const size_t ctLen = raw.size() - 12 - 16;
    out.assign(ctLen, '\0');
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, reinterpret_cast<const uint8_t*>(secret.data()), 128);
    int rc = mbedtls_gcm_auth_decrypt(&g, ctLen, raw.data(), 12, nullptr, 0, raw.data() + 12 + ctLen, 16,
                                      raw.data() + 12, reinterpret_cast<uint8_t*>(&out[0]));
    mbedtls_gcm_free(&g);
    return rc == 0;
}

// Minimal HTTPS request (server verified against the built-in CA bundle).
bool https(const char* method, const std::string& url, const char* const* headers, int headerCount,
           const std::string& body, std::string& response) {
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = !strcmp(method, "POST") ? HTTP_METHOD_POST : HTTP_METHOD_GET;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = 12000;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 2048;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    for (int i = 0; i + 1 < headerCount * 2; i += 2) esp_http_client_set_header(c, headers[i], headers[i + 1]);
    if (!body.empty()) esp_http_client_set_header(c, "Content-Type", "application/json");
    bool ok = esp_http_client_open(c, int(body.size())) == ESP_OK;
    if (ok && !body.empty()) ok = esp_http_client_write(c, body.data(), int(body.size())) == int(body.size());
    if (ok) {
        esp_http_client_fetch_headers(c);
        const int status = esp_http_client_get_status_code(c);
        response.clear();
        char buf[1024];
        int n;
        while ((n = esp_http_client_read(c, buf, sizeof(buf))) > 0) response.append(buf, size_t(n));
        ok = status >= 200 && status < 300;
        if (!ok) HD_LOG("CLOUD", "HTTP %d from %s", status, method);
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return ok;
}

// Signed + encrypted call to the device-sharing API (mirrors tuya_sharing.CustomerApi).
bool sharingGet(const Token& t, const std::string& path, const std::string& paramsJson, JsonDocument& result,
                const JsonDocument* filter) {
    const std::string rid = uuid4();
    const std::string hashKey = md5Hex(rid + t.refreshToken);
    const std::string secret = hmacHex(rid, hashKey).substr(0, 16);
    std::string query, encdata;
    if (!paramsJson.empty()) {
        encdata = gcmEncrypt(paramsJson, secret);
        query = "?encdata=" + urlEncode(encdata);
    }
    char ts[24];
    snprintf(ts, sizeof(ts), "%lld", (long long)time(nullptr) * 1000LL);
    std::string signStr = std::string("X-appKey=") + kClientId + "||X-requestId=" + rid + "||X-time=" + ts +
                          "||X-token=" + t.accessToken + encdata;
    const std::string sign = hmacHex(hashKey, signStr);
    const char* headers[] = {"X-appKey", kClientId,    "X-requestId", rid.c_str(), "X-sid",  "",
                             "X-time",   ts,           "X-token",     t.accessToken.c_str(), "X-sign", sign.c_str()};
    std::string resp;
    if (!https("GET", t.endpoint + path + query, headers, 6, "", resp)) return false;
    JsonDocument doc;
    if (deserializeJson(doc, resp)) return false;
    if (!(doc["success"] | false)) {
        HD_LOG("CLOUD", "API error %s: %s", doc["code"].as<std::string>().c_str(), doc["msg"] | "");
        return false;
    }
    std::string plain;
    if (!gcmDecrypt(doc["result"] | "", secret, plain)) return false;
    DeserializationError err = filter ? deserializeJson(result, plain, DeserializationOption::Filter(*filter))
                                      : deserializeJson(result, plain);
    return !err;
}

void revoke(const Token& t) {
    // Best effort: end the sharing session so no token stays valid.
    const std::string rid = uuid4();
    const std::string hashKey = md5Hex(rid + t.refreshToken);
    const std::string secret = hmacHex(rid, hashKey).substr(0, 16);
    std::string body = "{\"accessToken\":\"" + t.accessToken + "\",\"terminalId\":\"" + t.terminalId + "\"}";
    std::string enc = gcmEncrypt(body, secret);
    char ts[24];
    snprintf(ts, sizeof(ts), "%lld", (long long)time(nullptr) * 1000LL);
    std::string sign = hmacHex(hashKey, std::string("X-appKey=") + kClientId + "||X-requestId=" + rid +
                                            "||X-time=" + ts + "||X-token=" + t.accessToken + enc);
    const char* headers[] = {"X-appKey", kClientId, "X-requestId", rid.c_str(), "X-sid", "",
                             "X-time", ts, "X-token", t.accessToken.c_str(), "X-sign", sign.c_str()};
    std::string resp;
    https("POST", t.endpoint + "/v1.0/m/token/terminal/expire", headers, 6, "{\"encdata\":\"" + enc + "\"}", resp);
}

}  // namespace

SmartLifeImport& smartLifeImport() {
    static SmartLifeImport s;
    return s;
}

namespace {
// TLS (certificate parsing + 16 KB record buffers) does not fit in the internal
// RAM left after Wi-Fi, LVGL and the display buffers; give mbedTLS PSRAM.
void* tlsCalloc(size_t n, size_t size) {
    void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
void tlsFree(void* p) { heap_caps_free(p); }
}  // namespace

bool SmartLifeImport::start(const char* userCode, Notify notify) {
    static bool allocatorSet = false;
    if (!allocatorSet) {
        mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
        allocatorSet = true;
    }
    if (phase_ == Phase::RequestingQr || phase_ == Phase::WaitingForScan || phase_ == Phase::Fetching) return false;
    wipe();
    snprintf(userCode_, sizeof(userCode_), "%s", userCode);
    notify_ = notify;
    cancel_ = false;
    qr_[0] = error_[0] = '\0';
    setPhase(Phase::RequestingQr);
    return xTaskCreatePinnedToCore(taskEntry, "hd-import", 12 * 1024, this, 3, nullptr, 0) == pdPASS;
}

void SmartLifeImport::cancel() { cancel_ = true; }

void SmartLifeImport::wipe() {
    for (ImportedDevice& d : devices_) memset(&d, 0, sizeof(d));
    count_ = 0;
}

void SmartLifeImport::setPhase(Phase p) {
    phase_ = p;
    if (notify_) notify_();
}

void SmartLifeImport::fail(const char* why) {
    snprintf(error_, sizeof(error_), "%s", why);
    HD_LOG("CLOUD", "Import failed: %s", why);
    setPhase(Phase::Failed);
}

void SmartLifeImport::taskEntry(void* arg) {
    static_cast<SmartLifeImport*>(arg)->run();
    vTaskDelete(nullptr);
}

void SmartLifeImport::run() {
    if (time(nullptr) < 1735689600) {  // request signatures need real time
        for (int i = 0; i < 20 && time(nullptr) < 1735689600; ++i) vTaskDelay(pdMS_TO_TICKS(500));
        if (time(nullptr) < 1735689600) return fail("Clock not set - is the internet reachable?");
    }

    // 1. QR token for this user code.
    std::string resp;
    const std::string qrUrl = std::string(kLoginHost) + "/v1.0/m/life/home-assistant/qrcode/tokens?clientid=" +
                              kClientId + "&usercode=" + urlEncode(userCode_) + "&schema=" + kSchema;
    if (!https("POST", qrUrl, nullptr, 0, "", resp)) return fail("Couldn't reach Tuya. Check the internet.");
    {
        JsonDocument doc;
        if (deserializeJson(doc, resp) || !(doc["success"] | false)) return fail("Tuya didn't accept that user code.");
        const char* code = doc["result"]["qrcode"] | "";
        if (!*code) return fail("Tuya returned no QR code.");
        snprintf(qr_, sizeof(qr_), "tuyaSmart--qrLogin?token=%s", code);
    }
    HD_LOG("CLOUD", "QR ready; waiting for Smart Life scan");
    setPhase(Phase::WaitingForScan);

    // 2. Wait for the user to scan and confirm in Smart Life.
    Token tok;
    const std::string token = std::string(qr_ + strlen("tuyaSmart--qrLogin?token="));
    const uint32_t started = millis();
    for (;;) {
        if (cancel_) return setPhase(Phase::Idle);
        if (millis() - started > kScanTimeoutMs) return fail("The QR code expired. Try again.");
        vTaskDelay(pdMS_TO_TICKS(2500));
        const std::string url = std::string(kLoginHost) + "/v1.0/m/life/home-assistant/qrcode/tokens/" + token +
                                "?clientid=" + kClientId + "&usercode=" + urlEncode(userCode_);
        if (!https("GET", url, nullptr, 0, "", resp)) continue;
        JsonDocument doc;
        if (deserializeJson(doc, resp) || !(doc["success"] | false)) continue;  // not scanned yet
        JsonObject r = doc["result"];
        tok.endpoint = r["endpoint"] | "";
        tok.terminalId = r["terminal_id"] | "";
        tok.accessToken = r["access_token"] | "";
        tok.refreshToken = r["refresh_token"] | "";
        tok.uid = r["uid"] | "";
        if (!tok.endpoint.empty() && !tok.accessToken.empty()) break;
    }
    HD_LOG("CLOUD", "Smart Life authorised; fetching devices");
    setPhase(Phase::Fetching);

    // 3. Homes, then devices per home (only the fields we need).
    JsonDocument homes;
    if (!sharingGet(tok, "/v1.0/m/life/users/homes", "", homes, nullptr)) {
        revoke(tok);
        return fail("Couldn't read your Smart Life homes.");
    }
    JsonDocument filter;
    filter[0]["id"] = true;
    filter[0]["name"] = true;
    filter[0]["local_key"] = true;
    filter[0]["category"] = true;
    filter[0]["product_name"] = true;
    filter[0]["sub"] = true;
    int n = 0;
    for (JsonObject h : homes.as<JsonArray>()) {
        const std::string homeId = h["ownerId"].as<std::string>();
        const char* homeName = h["name"] | "";
        JsonDocument devs;
        if (!sharingGet(tok, "/v1.0/m/life/ha/home/devices", "{\"homeId\":\"" + homeId + "\"}", devs, &filter)) {
            continue;
        }
        for (JsonObject d : devs.as<JsonArray>()) {
            if (n >= kMaxDevices) break;
            const char* key = d["local_key"] | "";
            if ((d["sub"] | false) || strlen(key) != 16) continue;  // gateway sub-devices / no LAN key
            ImportedDevice& out = devices_[n++];
            copyStr(out.id, d["id"] | "");
            copyStr(out.name, d["name"] | "Tuya device");
            copyStr(out.key, key);
            copyStr(out.category, d["category"] | "");
            copyStr(out.product, d["product_name"] | "");
            copyStr(out.home, homeName);
        }
    }
    count_ = n;
    revoke(tok);
    tok.accessToken.assign(tok.accessToken.size(), '\0');
    tok.refreshToken.assign(tok.refreshToken.size(), '\0');
    HD_LOG("CLOUD", "Imported %d device(s); session revoked", n);
    setPhase(Phase::Done);
}

}  // namespace hd
