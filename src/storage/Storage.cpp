#include "storage/Storage.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <ArduinoJson.h>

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
    IrStore::clearAll();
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

namespace hd {

// ------------------------------------------------------------ IR buttons

namespace {
constexpr const char* kIrPath = "/ir.json";
constexpr const char* kIrTmp = "/ir.tmp";

struct PsramAllocator : ArduinoJson::Allocator {
    void* allocate(size_t n) override {
        void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return p ? p : malloc(n);
    }
    void deallocate(void* p) override { free(p); }
    void* reallocate(void* p, size_t n) override {
        void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return q ? q : realloc(p, n);
    }
};
PsramAllocator gIrAlloc;

SemaphoreHandle_t irMutex() {
    static SemaphoreHandle_t m = xSemaphoreCreateMutex();
    return m;
}

struct IrLock {
    IrLock() { xSemaphoreTake(irMutex(), portMAX_DELAY); }
    ~IrLock() { xSemaphoreGive(irMutex()); }
};

void readIr(JsonDocument& doc) {
    doc.clear();
    if (File f = LittleFS.open(kIrPath, "r")) {
        if (deserializeJson(doc, f)) doc.clear();
        f.close();
    }
    if (!doc.is<JsonObject>()) doc.to<JsonObject>();
}

bool writeIr(const JsonDocument& doc) {
    File f = LittleFS.open(kIrTmp, "w");
    if (!f) return false;
    const size_t n = serializeJson(doc, f);
    f.close();
    if (n == 0) {
        LittleFS.remove(kIrTmp);
        return false;
    }
    LittleFS.remove(kIrPath);
    return LittleFS.rename(kIrTmp, kIrPath);
}
}  // namespace

bool IrStore::loadPins(int& rx, int& tx) {
    IrLock l;
    JsonDocument doc(&gIrAlloc);
    readIr(doc);
    rx = doc["rx"] | -1;
    tx = doc["tx"] | -1;
    return rx >= 0 && tx >= 0;
}

bool IrStore::savePins(int rx, int tx) {
    IrLock l;
    JsonDocument doc(&gIrAlloc);
    readIr(doc);
    doc["rx"] = rx;
    doc["tx"] = tx;
    return writeIr(doc);
}

int IrStore::loadButtons(const char* deviceId, IrButton* out, int max) {
    IrLock l;
    JsonDocument doc(&gIrAlloc);
    readIr(doc);
    int n = 0;
    for (JsonVariantConst b : doc["remotes"][deviceId].as<JsonArrayConst>()) {
        if (n >= max) break;
        IrButton& btn = out[n];
        btn = IrButton();
        copyStr(btn.name, b["n"] | "");
        if (btn.name[0] && ir::deserialize(b["s"] | "", btn.signal)) ++n;
    }
    return n;
}

bool IrStore::saveButton(const char* deviceId, const char* name, const ir::Signal& s) {
    IrLock l;
    JsonDocument doc(&gIrAlloc);
    readIr(doc);
    JsonObject remotes = doc["remotes"].is<JsonObject>() ? doc["remotes"].as<JsonObject>() : doc["remotes"].to<JsonObject>();
    JsonArray list = remotes[deviceId].is<JsonArray>() ? remotes[deviceId].as<JsonArray>() : remotes[deviceId].to<JsonArray>();
    const std::string text = ir::serialize(s);
    for (JsonObject b : list) {
        if (!strcmp(b["n"] | "", name)) {
            b["s"] = text;
            return writeIr(doc);
        }
    }
    if (list.size() >= size_t(kMaxIrButtons)) return false;
    JsonObject b = list.add<JsonObject>();
    b["n"] = name;
    b["s"] = text;
    return writeIr(doc);
}

bool IrStore::removeButton(const char* deviceId, const char* name) {
    IrLock l;
    JsonDocument doc(&gIrAlloc);
    readIr(doc);
    JsonArray list = doc["remotes"][deviceId].as<JsonArray>();
    for (size_t i = 0; i < list.size(); ++i) {
        if (!strcmp(list[i]["n"] | "", name)) {
            list.remove(i);
            return writeIr(doc);
        }
    }
    return false;
}

bool IrStore::removeRemote(const char* deviceId) {
    IrLock l;
    JsonDocument doc(&gIrAlloc);
    readIr(doc);
    if (!doc["remotes"][deviceId].is<JsonArray>()) return true;
    doc["remotes"].as<JsonObject>().remove(deviceId);
    return writeIr(doc);
}

bool IrStore::clearAll() {
    IrLock l;
    LittleFS.remove(kIrPath);
    return true;
}

}  // namespace hd
