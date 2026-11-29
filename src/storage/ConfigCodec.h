// Home Deck — versioned configuration model and JSON codec.
//
// The persisted document never contains secrets: local keys live in the
// credential store and are referenced by `credentialRef`. Pure C++ (ArduinoJson
// only) so serialisation and migrations are unit-tested on host.
#pragma once

#include <string>

#include "devices/DeviceTypes.h"

namespace hd {

constexpr uint16_t kConfigSchemaVersion = 1;
constexpr size_t kMaxScenes = 8;
constexpr size_t kMaxSceneActions = 8;

struct Settings {
    char deviceName[kNameLen] = "Home Deck";
    char room[kNameLen] = "My Room";
    uint8_t displayBrightness = 70;    // 0-100 %
    uint16_t screenTimeoutSeconds = 120;  // 0 = never
    bool haptics = true;
    bool ledFeedback = false;
};

// One normalised step of a scene. Negative / unset fields are ignored.
struct SceneAction {
    char deviceId[kIdLen] = {};
    int8_t power = -1;        // -1 unset, 0 off, 1 on
    int8_t brightness = -1;   // 0-100
    int8_t colorTemp = -1;    // 0-100
    int16_t hue = -1;         // 0-359 (with saturation)
    int8_t saturation = -1;
    int8_t fanSpeed = -1;     // 1..N
    int8_t oscillation = -1;  // 0/1
};

struct Scene {
    char id[16] = {};
    char name[kNameLen] = {};
    char icon[16] = {};
    uint8_t actionCount = 0;
    SceneAction actions[kMaxSceneActions];
};

struct AppConfig {
    uint16_t schemaVersion = kConfigSchemaVersion;
    Settings settings;
    uint8_t deviceCount = 0;
    DeviceConfig devices[kMaxDevices];
    uint8_t sceneCount = 0;
    Scene scenes[kMaxScenes];

    // Restores defaults in place. AppConfig is ~19 KB: never create temporaries
    // of it on the (small) embedded task stacks.
    void reset();
    int findDevice(const char* id) const;
    // Adds or replaces (by id). Returns index or -1 when full.
    int upsertDevice(const DeviceConfig& d);
    bool removeDevice(const char* id);
};

enum class ConfigLoadResult { Ok, Migrated, Empty, ParseError, NewerSchema };

// Parses `json` into `out` (out is reset to defaults first). Applies schema
// migrations for older documents.
ConfigLoadResult configFromJson(const std::string& json, AppConfig& out);
std::string configToJson(const AppConfig& cfg, bool pretty = false);

// Single-device JSON (used by provisioning).
bool deviceFromJson(const char* json, DeviceConfig& out, std::string& error);
std::string deviceToJson(const DeviceConfig& d);

// Derives the credential-store key for a device ID ("k" + 8 hex digits).
std::string credentialRefFor(const char* deviceId);

}  // namespace hd
