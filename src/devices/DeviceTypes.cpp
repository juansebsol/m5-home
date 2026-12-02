#include "devices/DeviceTypes.h"

#include <cstring>

namespace hd {

const char* toString(DeviceType t) {
    switch (t) {
        case DeviceType::Light: return "light";
        case DeviceType::Fan: return "fan";
        case DeviceType::Plug: return "plug";
        case DeviceType::Switch: return "switch";
        case DeviceType::Sensor: return "sensor";
        case DeviceType::Remote: return "remote";
        default: return "unknown";
    }
}

DeviceType deviceTypeFromString(const char* s) {
    if (!s) return DeviceType::Unknown;
    if (!strcmp(s, "light")) return DeviceType::Light;
    if (!strcmp(s, "fan")) return DeviceType::Fan;
    if (!strcmp(s, "plug")) return DeviceType::Plug;
    if (!strcmp(s, "switch")) return DeviceType::Switch;
    if (!strcmp(s, "sensor")) return DeviceType::Sensor;
    if (!strcmp(s, "remote")) return DeviceType::Remote;
    return DeviceType::Unknown;
}

const char* toString(ConnectionState s) {
    switch (s) {
        case ConnectionState::Discovering: return "discovering";
        case ConnectionState::Connecting: return "connecting";
        case ConnectionState::Online: return "online";
        case ConnectionState::Offline: return "offline";
        case ConnectionState::AuthError: return "auth-error";
        case ConnectionState::Error: return "error";
        default: return "unknown";
    }
}

const char* toString(LightMode m) {
    switch (m) {
        case LightMode::White: return "white";
        case LightMode::Colour: return "colour";
        case LightMode::Scene: return "scene";
        case LightMode::Music: return "music";
        default: return "unknown";
    }
}

void copyStr(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) src = "";
    size_t n = strnlen(src, cap - 1);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

}  // namespace hd
