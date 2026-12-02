#include "storage/ConfigCodec.h"

#include <ArduinoJson.h>

#include <cstdio>
#include <cstring>

#include "drivers/tuya/TuyaCrypto.h"

namespace hd {

namespace {

void readEnum(JsonVariantConst arr, EnumMapping& m) {
    m = EnumMapping();
    if (!arr.is<JsonArrayConst>()) return;
    for (JsonVariantConst item : arr.as<JsonArrayConst>()) {
        if (m.count >= kMaxEnum) break;
        const char* value = nullptr;
        const char* label = nullptr;
        if (item.is<const char*>()) {
            value = item.as<const char*>();
        } else if (item.is<JsonObjectConst>()) {
            value = item["value"] | "";
            label = item["label"] | (const char*)nullptr;
        } else if (item.is<int>()) {
            static char num[12];
            snprintf(num, sizeof(num), "%d", item.as<int>());
            value = num;
        }
        if (!value || !*value) continue;
        copyStr(m.values[m.count], value);
        copyStr(m.labels[m.count], label ? label : value);
        ++m.count;
    }
}

void writeEnum(JsonObject parent, const char* key, const EnumMapping& m) {
    if (!m.count) return;
    JsonArray arr = parent[key].to<JsonArray>();
    for (uint8_t i = 0; i < m.count; ++i) {
        if (strcmp(m.values[i], m.labels[i]) == 0) {
            arr.add(m.values[i]);
        } else {
            JsonObject o = arr.add<JsonObject>();
            o["value"] = m.values[i];
            o["label"] = m.labels[i];
        }
    }
}

void readParams(JsonVariantConst j, ProfileParams& p) {
    p = ProfileParams();
    if (!j.is<JsonObjectConst>()) return;
    p.dpPower = j["power"] | 0;
    p.dpSpeed = j["speed"] | 0;
    p.dpOscillation = j["oscillation"] | 0;
    p.dpMode = j["mode"] | 0;
    p.dpTimer = j["timer"] | 0;
    if (j["speedValues"].is<JsonArrayConst>()) {
        p.speedIsEnum = true;
        readEnum(j["speedValues"], p.speeds);
    } else if (j["speedRange"].is<JsonArrayConst>()) {
        p.speedIsEnum = false;
        p.speedMin = j["speedRange"][0] | 1;
        p.speedMax = j["speedRange"][1] | 3;
    }
    readEnum(j["modes"], p.modes);
    readEnum(j["timers"], p.timers);
}

void writeParams(JsonObject o, const ProfileParams& p) {
    if (p.dpPower) o["power"] = p.dpPower;
    if (p.dpSpeed) {
        o["speed"] = p.dpSpeed;
        if (p.speedIsEnum) {
            writeEnum(o, "speedValues", p.speeds);
        } else {
            JsonArray r = o["speedRange"].to<JsonArray>();
            r.add(p.speedMin);
            r.add(p.speedMax);
        }
    }
    if (p.dpOscillation) o["oscillation"] = p.dpOscillation;
    if (p.dpMode) {
        o["mode"] = p.dpMode;
        writeEnum(o, "modes", p.modes);
    }
    if (p.dpTimer) {
        o["timer"] = p.dpTimer;
        writeEnum(o, "timers", p.timers);
    }
}

bool readDevice(JsonObjectConst j, DeviceConfig& d, std::string& error) {
    d = DeviceConfig();
    const char* id = j["id"] | "";
    if (!*id || strlen(id) >= kIdLen) {
        error = "device id missing or too long";
        return false;
    }
    copyStr(d.id, id);
    copyStr(d.name, j["name"] | id);
    copyStr(d.room, j["room"] | "");
    d.type = deviceTypeFromString(j["type"] | "unknown");
    const char* driver = j["driver"] | "tuya-lan";
    if (!strcmp(driver, "tuya-lan")) {
        d.driver = DriverType::TuyaLAN;
    } else if (!strcmp(driver, "shelly")) {
        d.driver = DriverType::Shelly;
    } else if (!strcmp(driver, "ir")) {
        d.driver = DriverType::IR;
    } else {
        error = "unsupported driver";
        return false;
    }
    const bool shelly = d.driver == DriverType::Shelly;
    if (d.driver == DriverType::IR) {  // buttons live in /ir.json
        copyStr(d.profile, j["profile"] | "ir-remote");
        if (d.type == DeviceType::Unknown) d.type = DeviceType::Remote;
        readParams(j["params"], d.params);
        return true;
    }
    copyStr(d.host, j["lastKnownIp"] | (j["host"] | ""));
    d.port = j["port"] | (shelly ? 80 : 6668);
    copyStr(d.protocolVersion, j["protocolVersion"] | (shelly ? (j["generation"] | "2") : ""));
    copyStr(d.profile, j["profile"] | (shelly ? "shelly-switch" : ""));
    if (!shelly) copyStr(d.credentialRef, j["credentialRef"] | credentialRefFor(id).c_str());
    readParams(j["params"], d.params);
    return true;
}

void writeDevice(JsonObject o, const DeviceConfig& d) {
    o["id"] = d.id;
    o["name"] = d.name;
    if (d.room[0]) o["room"] = d.room;
    o["type"] = toString(d.type);
    if (d.driver == DriverType::IR) {
        o["driver"] = "ir";
        o["profile"] = d.profile;
        return;
    }
    if (d.driver == DriverType::Shelly) {
        o["driver"] = "shelly";
        o["generation"] = d.protocolVersion;
    } else {
        o["driver"] = "tuya-lan";
        o["protocolVersion"] = d.protocolVersion;
    }
    if (d.host[0]) o["lastKnownIp"] = d.host;
    o["port"] = d.port;
    o["profile"] = d.profile;
    if (d.credentialRef[0]) o["credentialRef"] = d.credentialRef;
    JsonObject params = o["params"].to<JsonObject>();
    writeParams(params, d.params);
    if (params.size() == 0) o.remove("params");
}

void readScene(JsonObjectConst j, Scene& s) {
    s = Scene();
    copyStr(s.id, j["id"] | "");
    copyStr(s.name, j["name"] | s.id);
    copyStr(s.icon, j["icon"] | "layers");
    for (JsonObjectConst a : j["actions"].as<JsonArrayConst>()) {
        if (s.actionCount >= kMaxSceneActions) break;
        SceneAction& act = s.actions[s.actionCount];
        act = SceneAction();
        copyStr(act.deviceId, a["device"] | "");
        if (!act.deviceId[0]) continue;
        if (a["power"].is<bool>()) act.power = a["power"].as<bool>() ? 1 : 0;
        act.brightness = a["brightness"] | -1;
        act.colorTemp = a["colorTemp"] | -1;
        act.hue = a["hue"] | -1;
        act.saturation = a["saturation"] | -1;
        act.fanSpeed = a["speed"] | -1;
        if (a["oscillation"].is<bool>()) act.oscillation = a["oscillation"].as<bool>() ? 1 : 0;
        ++s.actionCount;
    }
}

void writeScene(JsonObject o, const Scene& s) {
    o["id"] = s.id;
    o["name"] = s.name;
    o["icon"] = s.icon;
    JsonArray arr = o["actions"].to<JsonArray>();
    for (uint8_t i = 0; i < s.actionCount; ++i) {
        const SceneAction& a = s.actions[i];
        JsonObject j = arr.add<JsonObject>();
        j["device"] = a.deviceId;
        if (a.power >= 0) j["power"] = a.power == 1;
        if (a.brightness >= 0) j["brightness"] = a.brightness;
        if (a.colorTemp >= 0) j["colorTemp"] = a.colorTemp;
        if (a.hue >= 0) j["hue"] = a.hue;
        if (a.saturation >= 0) j["saturation"] = a.saturation;
        if (a.fanSpeed >= 0) j["speed"] = a.fanSpeed;
        if (a.oscillation >= 0) j["oscillation"] = a.oscillation == 1;
    }
}

// Upgrades an older document in place. Returns false if it cannot.
bool migrate(JsonDocument& doc, uint16_t from) {
    // Schema 0: pre-release drafts stored devices under "deviceList" and the
    // address under "ip". Kept as the reference example of a migration step.
    if (from == 0) {
        if (doc["deviceList"].is<JsonArray>() && !doc["devices"].is<JsonArray>()) {
            doc["devices"] = doc["deviceList"];
            doc.remove("deviceList");
        }
        for (JsonObject d : doc["devices"].as<JsonArray>()) {
            if (d["ip"].is<const char*>() && !d["lastKnownIp"].is<const char*>()) {
                d["lastKnownIp"] = d["ip"];
                d.remove("ip");
            }
        }
        from = 1;
    }
    doc["schemaVersion"] = from;
    return from == kConfigSchemaVersion;
}

}  // namespace

void AppConfig::reset() {
    schemaVersion = kConfigSchemaVersion;
    settings = Settings();
    deviceCount = 0;
    for (DeviceConfig& d : devices) d = DeviceConfig();
    sceneCount = 0;
    for (Scene& sc : scenes) sc = Scene();
}

int AppConfig::findDevice(const char* id) const {
    for (uint8_t i = 0; i < deviceCount; ++i) {
        if (!strcmp(devices[i].id, id)) return i;
    }
    return -1;
}

int AppConfig::upsertDevice(const DeviceConfig& d) {
    int i = findDevice(d.id);
    if (i < 0) {
        if (deviceCount >= kMaxDevices) return -1;
        i = deviceCount++;
    }
    devices[i] = d;
    return i;
}

bool AppConfig::removeDevice(const char* id) {
    int i = findDevice(id);
    if (i < 0) return false;
    for (uint8_t k = uint8_t(i); k + 1 < deviceCount; ++k) devices[k] = devices[k + 1];
    devices[--deviceCount] = DeviceConfig();
    return true;
}

std::string credentialRefFor(const char* deviceId) {
    uint32_t h = tuya::crypto::crc32(reinterpret_cast<const uint8_t*>(deviceId), strlen(deviceId));
    char buf[12];
    snprintf(buf, sizeof(buf), "k%08x", unsigned(h));
    return std::string(buf);
}

ConfigLoadResult configFromJson(const std::string& json, AppConfig& out) {
    out.reset();
    if (json.empty()) return ConfigLoadResult::Empty;
    JsonDocument doc;
    if (deserializeJson(doc, json)) return ConfigLoadResult::ParseError;

    const uint16_t version = doc["schemaVersion"] | 0;
    if (version > kConfigSchemaVersion) return ConfigLoadResult::NewerSchema;
    bool migrated = false;
    if (version < kConfigSchemaVersion) {
        if (!migrate(doc, version)) return ConfigLoadResult::ParseError;
        migrated = true;
    }

    JsonObjectConst s = doc["settings"];
    if (!s.isNull()) {
        copyStr(out.settings.deviceName, s["deviceName"] | out.settings.deviceName);
        copyStr(out.settings.room, s["room"] | out.settings.room);
        out.settings.displayBrightness = s["displayBrightness"] | out.settings.displayBrightness;
        out.settings.screenTimeoutSeconds = s["screenTimeoutSeconds"] | out.settings.screenTimeoutSeconds;
        out.settings.haptics = s["haptics"] | out.settings.haptics;
        out.settings.ledFeedback = s["ledFeedback"] | out.settings.ledFeedback;
    }
    for (JsonObjectConst d : doc["devices"].as<JsonArrayConst>()) {
        DeviceConfig dc;
        std::string err;
        if (readDevice(d, dc, err)) out.upsertDevice(dc);
    }
    for (JsonObjectConst sc : doc["scenes"].as<JsonArrayConst>()) {
        if (out.sceneCount >= kMaxScenes) break;
        readScene(sc, out.scenes[out.sceneCount]);
        if (out.scenes[out.sceneCount].id[0]) ++out.sceneCount;
    }
    return migrated ? ConfigLoadResult::Migrated : ConfigLoadResult::Ok;
}

std::string configToJson(const AppConfig& cfg, bool pretty) {
    JsonDocument doc;
    doc["schemaVersion"] = kConfigSchemaVersion;
    JsonObject s = doc["settings"].to<JsonObject>();
    s["deviceName"] = cfg.settings.deviceName;
    s["room"] = cfg.settings.room;
    s["displayBrightness"] = cfg.settings.displayBrightness;
    s["screenTimeoutSeconds"] = cfg.settings.screenTimeoutSeconds;
    s["haptics"] = cfg.settings.haptics;
    s["ledFeedback"] = cfg.settings.ledFeedback;
    JsonArray devs = doc["devices"].to<JsonArray>();
    for (uint8_t i = 0; i < cfg.deviceCount; ++i) writeDevice(devs.add<JsonObject>(), cfg.devices[i]);
    JsonArray scenes = doc["scenes"].to<JsonArray>();
    for (uint8_t i = 0; i < cfg.sceneCount; ++i) writeScene(scenes.add<JsonObject>(), cfg.scenes[i]);
    std::string out;
    if (pretty) {
        serializeJsonPretty(doc, out);
    } else {
        serializeJson(doc, out);
    }
    return out;
}

bool deviceFromJson(const char* json, DeviceConfig& out, std::string& error) {
    JsonDocument doc;
    if (deserializeJson(doc, json)) {
        error = "invalid JSON";
        return false;
    }
    return readDevice(doc.as<JsonObjectConst>(), out, error);
}

std::string deviceToJson(const DeviceConfig& d) {
    JsonDocument doc;
    writeDevice(doc.to<JsonObject>(), d);
    std::string out;
    serializeJson(doc, out);
    return out;
}

}  // namespace hd
