#include "storage/Storage.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cstring>
#include <new>

#include "core/Log.h"

namespace hd {

namespace {
constexpr const char* kConfigPath = "/config.json";
constexpr const char* kConfigTmp = "/config.tmp";

struct CredBlob {
    char deviceId[kIdLen];
    char key[16];
};
}  // namespace

ConfigService& configService() {
    static ConfigService instance;
    return instance;
}

void ConfigService::lock() { xSemaphoreTakeRecursive(static_cast<SemaphoreHandle_t>(mutex_), portMAX_DELAY); }
void ConfigService::unlock() { xSemaphoreGiveRecursive(static_cast<SemaphoreHandle_t>(mutex_)); }

bool ConfigService::begin() {
    if (!mutex_) mutex_ = xSemaphoreCreateRecursiveMutex();
    if (!cfg_) {
        void* mem = heap_caps_malloc(sizeof(AppConfig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!mem) mem = malloc(sizeof(AppConfig));
        cfg_ = new (mem) AppConfig();
    }
    if (!LittleFS.begin(true /* format if mount fails */, "/littlefs", 4, "spiffs")) {
        HD_LOGE("LittleFS mount failed; configuration will not persist");
        loadStatus_ = "storage unavailable";
        return false;
    }
    std::string json;
    if (File f = LittleFS.open(kConfigPath, "r")) {
        json.reserve(f.size());
        while (f.available()) json.push_back(char(f.read()));
        f.close();
    }
    lock();
    ConfigLoadResult r = configFromJson(json, *cfg_);
    switch (r) {
        case ConfigLoadResult::Ok: loadStatus_ = "ok"; break;
        case ConfigLoadResult::Empty: loadStatus_ = "empty (defaults)"; break;
        case ConfigLoadResult::Migrated:
            loadStatus_ = "migrated";
            saveLocked();
            break;
        case ConfigLoadResult::ParseError:
            loadStatus_ = "corrupt (defaults; old file kept as /config.bad)";
            LittleFS.rename(kConfigPath, "/config.bad");
            break;
        case ConfigLoadResult::NewerSchema:
            loadStatus_ = "newer schema (read-only)";
            readOnly_ = true;
            break;
    }
    ++revision_;
    HD_LOG("STORAGE", "Config %s: %u device(s), %u scene(s)", loadStatus_, cfg_->deviceCount, cfg_->sceneCount);
    unlock();
    return true;
}

void ConfigService::snapshot(AppConfig& out) {
    lock();
    out = *cfg_;
    unlock();
}

bool ConfigService::saveLocked() {
    if (readOnly_) {
        HD_LOGE("Config is from a newer firmware; refusing to overwrite");
        return false;
    }
    std::string json = configToJson(*cfg_, true);
    File f = LittleFS.open(kConfigTmp, "w");
    if (!f) return false;
    size_t n = f.write(reinterpret_cast<const uint8_t*>(json.data()), json.size());
    f.close();
    if (n != json.size()) {
        LittleFS.remove(kConfigTmp);
        return false;
    }
    LittleFS.remove(kConfigPath);
    bool ok = LittleFS.rename(kConfigTmp, kConfigPath);
    HD_LOG("STORAGE", "Config saved (%u bytes)", unsigned(json.size()));
    return ok;
}

bool ConfigService::factoryReset() {
    lock();
    LittleFS.remove(kConfigPath);
    cfg_->reset();
    readOnly_ = false;
    ++revision_;
    unlock();
    return true;
}

// ------------------------------------------------------------ credentials

bool CredentialStore::setKey(const char* ref, const char* deviceId, const char* key16) {
    if (!ref || !*ref || strlen(ref) > 15 || !key16 || strlen(key16) != 16) return false;
    CredBlob blob{};
    copyStr(blob.deviceId, deviceId);
    memcpy(blob.key, key16, 16);
    Preferences p;
    if (!p.begin("hd_cred", false)) return false;
    bool ok = p.putBytes(ref, &blob, sizeof(blob)) == sizeof(blob);
    p.end();
    memset(&blob, 0, sizeof(blob));
    return ok;
}

bool CredentialStore::getKey(const char* ref, const char* deviceId, uint8_t out[16]) {
    CredBlob blob{};
    Preferences p;
    if (!p.begin("hd_cred", true)) return false;
    bool ok = p.getBytes(ref, &blob, sizeof(blob)) == sizeof(blob) && strncmp(blob.deviceId, deviceId, kIdLen) == 0;
    p.end();
    if (ok) memcpy(out, blob.key, 16);
    memset(&blob, 0, sizeof(blob));
    return ok;
}

bool CredentialStore::hasKey(const char* ref, const char* deviceId) {
    uint8_t k[16];
    bool ok = getKey(ref, deviceId, k);
    memset(k, 0, sizeof(k));
    return ok;
}

bool CredentialStore::removeKey(const char* ref) {
    if (!ref || !*ref) return true;  // devices without a key (e.g. Shelly)
    Preferences p;
    if (!p.begin("hd_cred", false)) return false;
    bool ok = p.remove(ref);
    p.end();
    return ok;
}

bool CredentialStore::clearAll() {
    Preferences p;
    if (!p.begin("hd_cred", false)) return false;
    bool ok = p.clear();
    p.end();
    return ok;
}

// ------------------------------------------------------------ Wi-Fi

bool WifiStore::save(const char* ssid, const char* password) {
    Preferences p;
    if (!p.begin("hd_wifi", false)) return false;
    bool ok = p.putString("ssid", ssid ? ssid : "") > 0;
    p.putString("pass", password ? password : "");
    p.end();
    return ok;
}

bool WifiStore::load(std::string& ssid, std::string& password) {
    Preferences p;
    if (!p.begin("hd_wifi", true)) return false;
    ssid = p.getString("ssid", "").c_str();
    password = p.getString("pass", "").c_str();
    p.end();
    return !ssid.empty();
}

bool WifiStore::clear() {
    Preferences p;
    if (!p.begin("hd_wifi", false)) return false;
    bool ok = p.clear();
    p.end();
    return ok;
}

}  // namespace hd
