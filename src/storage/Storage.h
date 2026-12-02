// Home Deck — persistent storage.
//
//  * ConfigService: non-secret JSON configuration on LittleFS (/config.json),
//    written atomically (temp file + rename). Thread-safe; the network task
//    and UI task take snapshots.
//  * CredentialStore: device local keys in NVS namespace "hd_cred".
//  * WifiStore: Wi-Fi credentials in NVS namespace "hd_wifi".
//
// NVS is not encrypted unless flash/NVS encryption is enabled (see
// docs/security.md). Secrets are never logged or returned over any API.
#pragma once

#include <cstdint>
#include <string>

#include "drivers/ir/IrCodec.h"
#include "storage/ConfigCodec.h"

namespace hd {

class ConfigService {
public:
    bool begin();  // mounts LittleFS and loads config (defaults if absent)
    // Copies the current configuration into `out` under the lock.
    void snapshot(AppConfig& out);
    // Runs `fn` on the live config under the lock, then saves if it returns true.
    template <typename Fn>
    bool mutate(Fn fn) {
        lock();
        bool changed = fn(*cfg_);
        bool ok = !changed || saveLocked();
        if (changed) ++revision_;
        unlock();
        return ok;
    }
    uint32_t revision() const { return revision_; }
    bool readOnly() const { return readOnly_; }
    const char* lastLoadStatus() const { return loadStatus_; }
    bool factoryReset();  // removes config.json (credentials handled separately)

private:
    void lock();
    void unlock();
    bool saveLocked();

    AppConfig* cfg_ = nullptr;  // allocated in PSRAM
    void* mutex_ = nullptr;
    volatile uint32_t revision_ = 0;
    bool readOnly_ = false;
    const char* loadStatus_ = "not loaded";
};

class CredentialStore {
public:
    static bool setKey(const char* credentialRef, const char* deviceId, const char* key16);
    // Returns false if missing or stored for a different device ID.
    static bool getKey(const char* credentialRef, const char* deviceId, uint8_t out[16]);
    static bool hasKey(const char* credentialRef, const char* deviceId);
    static bool removeKey(const char* credentialRef);
    static bool clearAll();
};

class WifiStore {
public:
    static bool save(const char* ssid, const char* password);
    static bool load(std::string& ssid, std::string& password);
    static bool clear();
};

// Learned IR buttons and the detected IR unit pins, in /ir.json (kept out of
// config.json because raw signals can be a few hundred numbers each).
constexpr int kMaxIrButtons = 16;
constexpr size_t kIrNameLen = 16;
struct IrButton {
    char name[kIrNameLen] = {};
    ir::Signal signal;
};

class IrStore {
public:
    static bool loadPins(int& rx, int& tx);
    static bool savePins(int rx, int tx);
    // Returns the number of buttons written to `out`.
    static int loadButtons(const char* deviceId, IrButton* out, int max);
    // Adds a button, or replaces the one with the same name.
    static bool saveButton(const char* deviceId, const char* name, const ir::Signal& s);
    static bool removeButton(const char* deviceId, const char* name);
    static bool removeRemote(const char* deviceId);
    static bool clearAll();
};

ConfigService& configService();

}  // namespace hd
