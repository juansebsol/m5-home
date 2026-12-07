#include "provisioning/SerialProvisioning.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>

#include <cstring>
#include <string>

#include "app/Application.h"
#include "core/Log.h"
#include "drivers/tuya/TuyaProtocol.h"
#include "hardware/Board.h"
#include "profiles/Profile.h"
#include "storage/Storage.h"
#include "ui/Ui.h"
#include "version.h"

#if HD_VOICE
#include "voice/VoiceService.h"
#endif

namespace hd {

namespace {

void reply(JsonDocument& doc) {
    std::string out;
    serializeJson(doc, out);
    printf("@HD %s\n", out.c_str());
}

void replyError(const char* cmd, const char* error) {
    JsonDocument doc;
    doc["ok"] = false;
    if (cmd) doc["cmd"] = cmd;
    doc["error"] = error;
    reply(doc);
}

void replyOk(const char* cmd) {
    JsonDocument doc;
    doc["ok"] = true;
    doc["cmd"] = cmd;
    reply(doc);
}

void wipe(JsonDocument& doc) { doc.clear(); }

bool validKey(const char* k) { return k && strlen(k) == 16; }

void writeState(JsonObject o, const DeviceState& s) {
    o["connection"] = toString(s.connection);
    o["known"] = s.known;
    o["power"] = s.power;
    o["brightness"] = s.brightness;
    o["colorTemp"] = s.colorTemp;
    o["mode"] = toString(s.mode);
    o["hue"] = s.hue;
    o["saturation"] = s.saturation;
    o["fanSpeed"] = s.fanSpeed;
    o["oscillation"] = s.oscillation;
    o["fanMode"] = s.fanMode;
    o["pending"] = s.pending;
    o["latencyMs"] = s.latencyMs;
    o["lastSeenAgoMs"] = s.lastSeenMs ? millis() - s.lastSeenMs : 0;
    if (s.lastError[0]) o["lastError"] = s.lastError;
}

bool parseAction(const char* a, CommandType& t) {
    struct { const char* name; CommandType type; } map[] = {
        {"power", CommandType::SetPower},          {"toggle", CommandType::TogglePower},
        {"brightness", CommandType::SetBrightness}, {"colorTemp", CommandType::SetColorTemp},
        {"color", CommandType::SetColor},          {"white", CommandType::SetWhiteMode},
        {"speed", CommandType::SetFanSpeed},       {"oscillation", CommandType::SetOscillation},
        {"mode", CommandType::SetFanMode},         {"timer", CommandType::SetTimer},
        {"refresh", CommandType::Refresh},         {"rediscover", CommandType::Rediscover},
        {"ir", CommandType::SendIr},
    };
    for (auto& m : map) {
        if (!strcmp(a, m.name)) {
            t = m.type;
            return true;
        }
    }
    return false;
}

}  // namespace

SerialProvisioning& provisioning() {
    static SerialProvisioning p;
    return p;
}

void SerialProvisioning::begin() {
    HD_LOG("BOOT", "Serial provisioning ready (send {\"cmd\":\"help\"})");
}

void SerialProvisioning::poll() {
    while (Serial.available() > 0) {
        int c = Serial.read();
        if (c < 0) break;
        if (c == '\r') continue;
        if (c == '\n') {
            if (!overflow_ && len_ > 0) {
                line_[len_] = '\0';
                handleLine(line_);
            } else if (overflow_) {
                replyError(nullptr, "line too long");
            }
            memset(line_, 0, sizeof(line_));  // do not leave secrets in RAM
            len_ = 0;
            overflow_ = false;
            continue;
        }
        if (len_ + 1 < sizeof(line_)) {
            line_[len_++] = char(c);
        } else {
            overflow_ = true;
        }
    }
}

void SerialProvisioning::onEvent(const AppEvent& e) {
    JsonDocument doc;
    switch (e.kind) {
        case EventKind::CommandResult:
            doc["event"] = "result";
            doc["token"] = e.token;
            doc["ok"] = e.ok;
            doc["device"] = e.deviceId;
            if (e.text[0]) doc["message"] = e.text;
            break;
        case EventKind::SceneResult:
            doc["event"] = "scene";
            doc["ok"] = e.ok;
            doc["message"] = e.text;
            break;
        case EventKind::DeviceState:
            if (!streamStates_) return;
            doc["event"] = "state";
            doc["device"] = e.deviceId;
            writeState(doc["state"].to<JsonObject>(), e.state);
            break;
        default:
            return;
    }
    reply(doc);
}

void SerialProvisioning::handleLine(char* line) {
    // Skip noise (e.g. bytes received while the host opened the port).
    if (char* brace = strchr(line, '{')) line = brace;
    while (*line == ' ') ++line;
    if (strstr(line, "help") == line) {
        printf("@HD {\"ok\":true,\"usage\":\"send one JSON object per line, e.g. {\\\"cmd\\\":\\\"hello\\\"}. "
               "Commands: hello, diag, discover, events, wifi.set, device.add, device.setKey, device.rename, "
               "device.remove, device.list, device.command, scene.run, config.get, config.import, settings.set, "
               "reboot, reset\"}\n");
#if HD_VOICE
        printf("@HD {\"ok\":true,\"voice\":\"plain-text commands: listen, words, wake, bench, mem\"}\n");
#endif
        return;
    }
#if HD_VOICE
    if (*line != '{' && voice::service().handleSerial(line)) return;  // listen, words, wake, bench, mem
#endif
    if (*line != '{') {
        replyError(nullptr, "expected a JSON object");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, line)) {
        replyError(nullptr, "invalid JSON");
        return;
    }
    const char* cmd = doc["cmd"] | "";
    UiModel& m = app().model();

    if (!strcmp(cmd, "hello") || !strcmp(cmd, "info")) {
        JsonDocument r;
        r["ok"] = true;
        r["cmd"] = cmd;
        r["name"] = "Home Deck";
        r["version"] = HD_VERSION;
        r["build"] = HD_BUILD_DATE;
        r["board"] = board().boardName();
        r["pmic"] = board().pmicName();
        r["mac"] = board().macAddress();
        r["devices"] = m.config->deviceCount;
        r["profiles"] = profiles::profileList();
        JsonObject w = r["wifi"].to<JsonObject>();
        w["configured"] = m.wifiConfigured;
        w["connected"] = m.wifiUp;
        w["ssid"] = m.ssid;
        w["ip"] = m.ip;
        w["rssi"] = m.rssi;
        r["configStatus"] = configService().lastLoadStatus();
        reply(r);
    } else if (!strcmp(cmd, "diag")) {
        JsonDocument r;
        r["ok"] = true;
        r["cmd"] = cmd;
        r["uptimeS"] = millis() / 1000;
        r["heapFree"] = ESP.getFreeHeap();
        r["heapMin"] = ESP.getMinFreeHeap();
        r["heapLargest"] = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
        r["psramFree"] = ESP.getFreePsram();
        r["battery"] = board().batteryLevel();
        r["charging"] = board().charging();
        r["usbPower"] = board().externalPower();
        r["wifiRssi"] = m.rssi;
        r["droppedEvents"] = app().droppedEvents();
        reply(r);
        app().printNetworkDiagnostics();
    } else if (!strcmp(cmd, "discover")) {
        // The network task prints one "discovered" event per beacon source.
        app().printDiscovered();
    } else if (!strcmp(cmd, "ui.tap")) {
        ui::injectTap(doc["x"] | 160, doc["y"] | 120, doc["hold"] | 90);
        replyOk(cmd);
    } else if (!strcmp(cmd, "ir.selftest")) {
        app().irSelfTest();  // result arrives as an "irSelfTest" event line
        replyOk(cmd);
    } else if (!strcmp(cmd, "ui.swipe")) {
        ui::injectSwipe(doc["x1"] | 160, doc["y1"] | 180, doc["x2"] | 160, doc["y2"] | 60, doc["ms"] | 300);
        replyOk(cmd);
    } else if (!strcmp(cmd, "ui.screenshot")) {
        ui::dumpScreen();
        replyOk(cmd);
    } else if (!strcmp(cmd, "wifi.scanBackground")) {
        app().requestWifiScan();  // same path as the on-screen picker; result is logged
        replyOk(cmd);
    } else if (!strcmp(cmd, "wifi.scan")) {
        const int n = WiFi.scanNetworks(false, false);
        JsonDocument r;
        r["ok"] = n >= 0;
        r["cmd"] = cmd;
        r["count"] = n;
        r["mode"] = int(WiFi.getMode());
        JsonArray arr = r["networks"].to<JsonArray>();
        for (int i = 0; i < n && i < 30; ++i) {
            JsonObject o = arr.add<JsonObject>();
            o["ssid"] = WiFi.SSID(i).c_str();
            o["rssi"] = WiFi.RSSI(i);
            o["ch"] = WiFi.channel(i);
        }
        WiFi.scanDelete();
        reply(r);
    } else if (!strcmp(cmd, "events")) {
        streamStates_ = doc["on"] | true;
        replyOk(cmd);
    } else if (!strcmp(cmd, "wifi.set")) {
        const char* ssid = doc["ssid"] | "";
        const char* pass = doc["password"] | "";
        if (!*ssid || strlen(ssid) > 32 || strlen(pass) > 64) {
            wipe(doc);
            replyError(cmd, "ssid required (max 32 chars), password max 64 chars");
            return;
        }
        bool ok = WifiStore::save(ssid, pass);
        wipe(doc);
        if (!ok) {
            replyError(cmd, "could not store credentials");
            return;
        }
        HD_LOG("WIFI", "Credentials updated over USB");
        app().reconnectWifi();
        replyOk("wifi.set");
    } else if (!strcmp(cmd, "device.add")) {
        JsonVariant dev = doc["device"];
        if (!dev.is<JsonObject>()) {
            wipe(doc);
            replyError(cmd, "device object required");
            return;
        }
        std::string devJson;
        serializeJson(dev, devJson);
        DeviceConfig d;
        std::string err;
        if (!deviceFromJson(devJson.c_str(), d, err)) {
            wipe(doc);
            replyError(cmd, err.c_str());
            return;
        }
        if (!profiles::findProfile(d.profile)) {
            wipe(doc);
            replyError(cmd, "unknown profile");
            return;
        }
        const char* key = doc["localKey"] | (const char*)nullptr;
        if (key && !validKey(key)) {
            wipe(doc);
            replyError(cmd, "localKey must be exactly 16 characters");
            return;
        }
        if (key && !CredentialStore::setKey(d.credentialRef, d.id, key)) {
            wipe(doc);
            replyError(cmd, "could not store key");
            return;
        }
        wipe(doc);
        int idx = -1;
        bool saved = configService().mutate([&](AppConfig& c) {
            idx = c.upsertDevice(d);
            return idx >= 0;
        });
        if (idx < 0 || !saved) {
            replyError(cmd, idx < 0 ? "device limit reached" : "could not save configuration");
            return;
        }
        HD_LOG("STORAGE", "Device %s (%s) saved%s", d.name, d.id, key ? " with key" : "");
        app().reloadConfig();
        JsonDocument r;
        r["ok"] = true;
        r["cmd"] = "device.add";
        r["id"] = d.id;
        r["hasKey"] = CredentialStore::hasKey(d.credentialRef, d.id);
        reply(r);
    } else if (!strcmp(cmd, "device.setKey")) {
        const char* id = doc["id"] | "";
        const char* key = doc["localKey"] | "";
        int i = m.indexOf(id);
        if (i < 0 || !validKey(key)) {
            wipe(doc);
            replyError(cmd, i < 0 ? "unknown device" : "localKey must be exactly 16 characters");
            return;
        }
        bool ok = CredentialStore::setKey(m.config->devices[i].credentialRef, id, key);
        wipe(doc);
        if (!ok) {
            replyError("device.setKey", "could not store key");
            return;
        }
        HD_LOG("STORAGE", "Local key updated for %s", m.config->devices[i].name);
        app().reloadConfig();
        replyOk("device.setKey");
    } else if (!strcmp(cmd, "device.rename")) {
        const char* id = doc["id"] | "";
        const char* name = doc["name"] | "";
        if (!*name) {
            replyError(cmd, "name required");
            return;
        }
        bool found = false;
        configService().mutate([&](AppConfig& c) {
            int i = c.findDevice(id);
            if (i < 0) return false;
            copyStr(c.devices[i].name, name);
            if (doc["room"].is<const char*>()) copyStr(c.devices[i].room, doc["room"].as<const char*>());
            found = true;
            return true;
        });
        if (!found) {
            replyError(cmd, "unknown device");
            return;
        }
        app().reloadConfig();
        replyOk(cmd);
    } else if (!strcmp(cmd, "device.remove")) {
        const char* id = doc["id"] | "";
        char ref[kIdLen] = {};
        bool found = false;
        configService().mutate([&](AppConfig& c) {
            int i = c.findDevice(id);
            if (i < 0) return false;
            copyStr(ref, c.devices[i].credentialRef);
            c.removeDevice(id);
            // Drop scene actions that referenced the device.
            for (uint8_t s = 0; s < c.sceneCount; ++s) {
                Scene& sc = c.scenes[s];
                uint8_t w = 0;
                for (uint8_t a = 0; a < sc.actionCount; ++a) {
                    if (strcmp(sc.actions[a].deviceId, id) != 0) sc.actions[w++] = sc.actions[a];
                }
                sc.actionCount = w;
            }
            found = true;
            return true;
        });
        if (!found) {
            replyError(cmd, "unknown device");
            return;
        }
        CredentialStore::removeKey(ref);
        app().reloadConfig();
        replyOk(cmd);
    } else if (!strcmp(cmd, "device.list")) {
        JsonDocument r;
        r["ok"] = true;
        r["cmd"] = cmd;
        JsonArray arr = r["devices"].to<JsonArray>();
        for (uint8_t i = 0; i < m.config->deviceCount; ++i) {
            const DeviceConfig& d = m.config->devices[i];
            JsonObject o = arr.add<JsonObject>();
            o["id"] = d.id;
            o["name"] = d.name;
            o["type"] = toString(d.type);
            o["profile"] = d.profile;
            o["protocolVersion"] = d.protocolVersion;
            o["host"] = d.host;
            o["hasKey"] = CredentialStore::hasKey(d.credentialRef, d.id);
            o["capabilities"] = m.caps[i];
            writeState(o["state"].to<JsonObject>(), m.states[i]);
        }
        reply(r);
    } else if (!strcmp(cmd, "device.command")) {
        DeviceCommand c;
        copyStr(c.deviceId, doc["id"] | "");
        if (m.indexOf(c.deviceId) < 0 || !parseAction(doc["action"] | "", c.type)) {
            replyError(cmd, "unknown device or action");
            return;
        }
        JsonVariant v = doc["value"];
        c.value = v.is<bool>() ? (v.as<bool>() ? 1 : 0) : (v | 0);
        c.hue = doc["hue"] | 0;
        c.saturation = doc["saturation"] | 100;
        uint32_t token = app().sendCommand(c);
        JsonDocument r;
        r["ok"] = token != 0;
        r["cmd"] = cmd;
        r["token"] = token;
        reply(r);
    } else if (!strcmp(cmd, "scene.run")) {
        app().runScene(doc["id"] | "all-off");
        replyOk(cmd);
    } else if (!strcmp(cmd, "config.get")) {
        JsonDocument r;
        r["ok"] = true;
        r["cmd"] = cmd;
        std::string json = configToJson(*m.config);
        r["config"] = serialized(json.c_str());
        reply(r);
    } else if (!strcmp(cmd, "config.import")) {
        JsonVariant cfg = doc["config"];
        if (!cfg.is<JsonObject>()) {
            replyError(cmd, "config object required");
            return;
        }
        std::string json;
        serializeJson(cfg, json);
        AppConfig* parsed = new AppConfig();
        ConfigLoadResult res = configFromJson(json, *parsed);
        if (res == ConfigLoadResult::ParseError || res == ConfigLoadResult::NewerSchema) {
            delete parsed;
            replyError(cmd, "configuration rejected (invalid or newer schema)");
            return;
        }
        bool ok = configService().mutate([&](AppConfig& c) {
            c = *parsed;
            return true;
        });
        delete parsed;
        app().reloadConfig();
        ok ? replyOk(cmd) : replyError(cmd, "could not save configuration");
    } else if (!strcmp(cmd, "settings.set")) {
        configService().mutate([&](AppConfig& c) {
            Settings& s = c.settings;
            if (doc["displayBrightness"].is<int>()) s.displayBrightness = uint8_t(constrain(doc["displayBrightness"].as<int>(), 5, 100));
            if (doc["screenTimeoutSeconds"].is<int>()) s.screenTimeoutSeconds = uint16_t(constrain(doc["screenTimeoutSeconds"].as<int>(), 0, 3600));
            if (doc["haptics"].is<bool>()) s.haptics = doc["haptics"];
            if (doc["ledFeedback"].is<bool>()) s.ledFeedback = doc["ledFeedback"];
            if (doc["room"].is<const char*>()) copyStr(s.room, doc["room"].as<const char*>());
            if (doc["deviceName"].is<const char*>()) copyStr(s.deviceName, doc["deviceName"].as<const char*>());
            return true;
        });
        app().reloadConfig();
        replyOk(cmd);
    } else if (!strcmp(cmd, "reboot")) {
        replyOk(cmd);
        Serial.flush();
        delay(100);
        ESP.restart();
    } else if (!strcmp(cmd, "reset")) {
        if (strcmp(doc["confirm"] | "", "ERASE") != 0) {
            replyError(cmd, "send {\"cmd\":\"reset\",\"confirm\":\"ERASE\"} to erase configuration, keys and Wi-Fi");
            return;
        }
        configService().factoryReset();
        CredentialStore::clearAll();
        WifiStore::clear();
        HD_LOG("STORAGE", "Configuration reset; rebooting");
        replyOk(cmd);
        Serial.flush();
        delay(200);
        ESP.restart();
    } else {
        replyError(cmd, "unknown command");
    }
}

}  // namespace hd
