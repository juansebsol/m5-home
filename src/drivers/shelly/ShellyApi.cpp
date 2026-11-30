#include "drivers/shelly/ShellyApi.h"

#include <ArduinoJson.h>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hd {
namespace shelly {

namespace {

uint32_t toUnits(double v, double scale) {
    if (!(v > 0)) return 0;  // also rejects NaN
    const double r = std::round(v * scale);
    return r > 4e9 ? 4000000000u : uint32_t(r);
}

}  // namespace

bool parseHttpResponse(const char* data, size_t len, HttpResponse& out) {
    out = HttpResponse();
    if (!data || len < 12 || strncmp(data, "HTTP/1.", 7) != 0) return false;
    out.status = atoi(data + 9);
    const char* end = data + len;
    for (const char* p = data; p + 3 < end; ++p) {
        if (p[0] == '\r' && p[1] == '\n' && p[2] == '\r' && p[3] == '\n') {
            out.body = p + 4;
            out.bodyLen = size_t(end - out.body);
            return out.status > 0;
        }
    }
    return false;
}

bool parseInfo(const char* json, size_t len, Info& out) {
    out = Info();
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) return false;
    if (doc["gen"].is<int>()) {
        out.gen = uint8_t(doc["gen"].as<int>());
        copyStr(out.id, doc["id"] | "");
        copyStr(out.name, doc["name"] | "");
        copyStr(out.model, doc["model"] | "");
        copyStr(out.app, doc["app"] | "");
        out.authEnabled = doc["auth_en"] | false;
        return out.gen >= 2 && out.id[0];
    }
    if (doc["type"].is<const char*>()) {  // Gen1
        out.gen = 1;
        copyStr(out.model, doc["type"] | "");
        out.authEnabled = doc["auth"] | false;
        return true;
    }
    return false;
}

bool parseStatus(const char* json, size_t len, uint8_t gen, uint8_t channel, Status& out) {
    out = Status();
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) return false;
    if (gen >= 2) {
        if (!doc["output"].is<bool>()) return false;
        out.output = doc["output"].as<bool>();
        if (doc["apower"].is<double>()) {
            out.hasMeter = true;
            out.powerDw = toUnits(doc["apower"].as<double>(), 10);
            out.voltageDv = uint16_t(toUnits(doc["voltage"] | 0.0, 10));
            out.currentMa = uint16_t(toUnits(doc["current"] | 0.0, 1000));
            out.energyWh = toUnits(doc["aenergy"]["total"] | 0.0, 1);
        }
        return true;
    }
    JsonVariantConst relay = doc["relays"][channel];
    if (!relay["ison"].is<bool>()) return false;
    out.output = relay["ison"].as<bool>();
    JsonVariantConst meter = doc["meters"][channel];
    if (meter["power"].is<double>()) {
        out.hasMeter = true;
        out.powerDw = toUnits(meter["power"].as<double>(), 10);
        out.energyWh = toUnits((meter["total"] | 0.0) / 60.0, 1);  // Gen1 reports watt-minutes
    }
    return true;
}

bool parseSetReply(const char* json, size_t len, uint8_t gen) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObject>()) return false;
    if (gen >= 2) return doc["was_on"].is<bool>();
    return doc["ison"].is<bool>();
}

std::string statusPath(uint8_t gen, uint8_t channel) {
    char buf[48];
    if (gen >= 2) {
        snprintf(buf, sizeof(buf), "/rpc/Switch.GetStatus?id=%u", channel);
    } else {
        snprintf(buf, sizeof(buf), "/status");
    }
    return buf;
}

std::string setPath(uint8_t gen, uint8_t channel, bool on) {
    char buf[48];
    if (gen >= 2) {
        snprintf(buf, sizeof(buf), "/rpc/Switch.Set?id=%u&on=%s", channel, on ? "true" : "false");
    } else {
        snprintf(buf, sizeof(buf), "/relay/%u?turn=%s", channel, on ? "on" : "off");
    }
    return buf;
}

std::string buildGet(const char* host, const std::string& path) {
    std::string r = "GET ";
    r += path;
    r += " HTTP/1.0\r\nHost: ";
    r += host;
    r += "\r\nConnection: close\r\n\r\n";
    return r;
}

std::string friendlyModel(const Info& info) {
    const char* app = info.app;
    if (!app[0]) {
        if (!strncmp(info.model, "SHPLG", 5)) return "Shelly Plug";
        return info.model[0] ? std::string("Shelly ") + info.model : "Shelly device";
    }
    // Split CamelCase runs: "PlusPlugS" -> "Plus Plug S", "PlugUS" -> "Plug US".
    std::string out = "Shelly ";
    for (size_t i = 0; app[i]; ++i) {
        const bool upper = isupper(static_cast<unsigned char>(app[i]));
        if (i > 0 && upper && islower(static_cast<unsigned char>(app[i - 1]))) out += ' ';
        out += app[i];
    }
    return out;
}

DeviceType deviceTypeFor(const Info& info) {
    if (strstr(info.app, "Plug") || !strncmp(info.model, "SHPLG", 5) || !strncmp(info.model, "SNPL", 4)) {
        return DeviceType::Plug;
    }
    return DeviceType::Switch;
}

void toDps(const Status& s, tuya::Dps& out) {
    out.set(kDpOutput, tuya::DpValue::boolean(s.output));
    if (!s.hasMeter) return;
    out.set(kDpPower, tuya::DpValue::integer(int32_t(s.powerDw)));
    out.set(kDpVoltage, tuya::DpValue::integer(s.voltageDv));
    out.set(kDpCurrent, tuya::DpValue::integer(s.currentMa));
    out.set(kDpEnergy, tuya::DpValue::integer(int32_t(s.energyWh)));
}

}  // namespace shelly
}  // namespace hd
