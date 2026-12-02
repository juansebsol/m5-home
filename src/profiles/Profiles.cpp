#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "profiles/Profile.h"

namespace hd {
namespace profiles {

using tuya::DpValue;
using tuya::Dps;

namespace {

inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline uint8_t pct(int32_t raw, int32_t lo, int32_t hi) {
    if (hi <= lo) return 0;
    return uint8_t(clampi((clampi(raw, lo, hi) - lo) * 100 + (hi - lo) / 2, 0, 100 * (hi - lo)) / (hi - lo));
}
inline int32_t fromPct(int32_t p, int32_t lo, int32_t hi) { return lo + (clampi(p, 0, 100) * (hi - lo) + 50) / 100; }

template <typename T>
bool setIfChanged(T& field, T v) {
    if (field == v) return false;
    field = v;
    return true;
}

int enumIndex(const EnumMapping& m, const std::string& v) {
    for (uint8_t i = 0; i < m.count; ++i) {
        if (v == m.values[i]) return i;
    }
    return -1;
}

}  // namespace

void hsvToRgb(uint16_t hue, uint8_t s, uint8_t v, uint8_t& r, uint8_t& g, uint8_t& b) {
    hue %= 360;
    const uint32_t region = hue / 60;
    const uint32_t rem = (hue % 60) * 255 / 60;
    const uint8_t p = uint8_t((v * (255 - s)) / 255);
    const uint8_t q = uint8_t((v * (255 - (s * rem) / 255)) / 255);
    const uint8_t t = uint8_t((v * (255 - (s * (255 - rem)) / 255)) / 255);
    switch (region) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        default: r = v; g = p; b = q; break;
    }
}

// ============================================================ Legacy light
//
// Feit Electric BPA800/RGBW/AG/2 ("Color Lights", Tuya category dj) exposes
// the legacy datapoint layout observed on the device:
//   1 power (bool)   2 mode ("white"|"colour"|"scene"|...)   3 brightness (25-255)
//   4 colour temperature (0-255)   5 colour "rrggbb0hhhssvv"   6-10 scenes
// Ranges follow TinyTuya's "type A" bulb handling; see docs/device-profiles.md
// for which values have been physically validated.
namespace legacy_light {

constexpr int32_t kBrightMin = 25;
constexpr int32_t kBrightMax = 255;
constexpr int32_t kTempMin = 0;
constexpr int32_t kTempMax = 255;
constexpr uint8_t kColourValueMin = 25;  // keep colour mode visibly lit

uint8_t brightnessToPercent(int32_t raw) { return pct(raw, kBrightMin, kBrightMax); }
int32_t percentToBrightness(uint8_t p) { return fromPct(p, kBrightMin, kBrightMax); }

bool parseColour(const std::string& s, uint16_t& hue, uint8_t& sat, uint8_t& val) {
    if (s.size() != 14) return false;
    for (char c : s) {
        if (!isxdigit(static_cast<unsigned char>(c))) return false;
    }
    hue = uint16_t(strtoul(s.substr(6, 4).c_str(), nullptr, 16) % 360);
    sat = uint8_t(strtoul(s.substr(10, 2).c_str(), nullptr, 16));
    val = uint8_t(strtoul(s.substr(12, 2).c_str(), nullptr, 16));
    return true;
}

std::string encodeColour(uint16_t hue, uint8_t sat, uint8_t val) {
    uint8_t r, g, b;
    hsvToRgb(hue % 360, sat, val, r, g, b);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02x%02x%02x%04x%02x%02x", r, g, b, hue % 360, sat, val);
    return std::string(buf);
}

}  // namespace legacy_light

class LegacyLightProfile : public IProfile {
public:
    const char* id() const override { return "feit-rgbw-v1"; }
    DeviceType deviceType() const override { return DeviceType::Light; }
    uint32_t capabilities(const ProfileParams&) const override {
        return cap::Power | cap::Brightness | cap::ColorTemp | cap::Color;
    }

    bool applyDps(const Dps& dps, const ProfileParams&, DeviceState& st) const override {
        bool changed = false;
        if (const DpValue* v = dps.get(1)) {
            if (v->type == DpValue::Type::Bool) changed |= setIfChanged(st.power, v->b);
        }
        if (const DpValue* v = dps.get(2)) {
            if (v->type == DpValue::Type::String) {
                LightMode m = v->s == "white" ? LightMode::White
                              : v->s == "colour" ? LightMode::Colour
                              : v->s.compare(0, 5, "scene") == 0 ? LightMode::Scene
                              : v->s == "music" ? LightMode::Music
                                                : LightMode::Unknown;
                changed |= setIfChanged(st.mode, m);
            }
        }
        if (const DpValue* v = dps.get(4)) {
            if (v->type == DpValue::Type::Int) {
                changed |= setIfChanged(st.colorTemp, pct(v->i, legacy_light::kTempMin, legacy_light::kTempMax));
            }
        }
        if (const DpValue* v = dps.get(5)) {
            uint16_t h;
            uint8_t s, val;
            if (v->type == DpValue::Type::String && legacy_light::parseColour(v->s, h, s, val)) {
                changed |= setIfChanged(st.hue, h);
                changed |= setIfChanged(st.saturation, uint8_t((s * 100 + 127) / 255));
                changed |= setIfChanged(st.value, uint8_t((val * 100 + 127) / 255));
            }
        }
        // Brightness shown to the user depends on the active mode.
        if (st.mode == LightMode::Colour) {
            changed |= setIfChanged(st.brightness, st.value);
        } else if (const DpValue* v = dps.get(3)) {
            if (v->type == DpValue::Type::Int) {
                changed |= setIfChanged(st.brightness, legacy_light::brightnessToPercent(v->i));
            }
        }
        if (!st.known && dps.get(1)) {
            st.known = true;
            changed = true;
        }
        return changed;
    }

    bool buildDps(const DeviceCommand& c, const ProfileParams&, const DeviceState& st, Dps& out) const override {
        auto colourValue = [](int32_t p) {
            int32_t v = (clampi(p, 0, 100) * 255 + 50) / 100;
            return uint8_t(v < legacy_light::kColourValueMin ? legacy_light::kColourValueMin : v);
        };
        auto sat255 = [](int32_t p) { return uint8_t((clampi(p, 0, 100) * 255 + 50) / 100); };
        switch (c.type) {
            case CommandType::SetPower:
                out.set(1, DpValue::boolean(c.value != 0));
                return true;
            case CommandType::TogglePower:
                out.set(1, DpValue::boolean(!st.power));
                return true;
            case CommandType::SetBrightness: {
                if (!st.power) out.set(1, DpValue::boolean(true));
                if (st.mode == LightMode::Colour) {
                    out.set(5, DpValue::string(legacy_light::encodeColour(st.hue, sat255(st.saturation),
                                                                          colourValue(c.value))));
                } else {
                    out.set(3, DpValue::integer(legacy_light::percentToBrightness(uint8_t(clampi(c.value, 0, 100)))));
                }
                return true;
            }
            case CommandType::SetColorTemp:
                if (!st.power) out.set(1, DpValue::boolean(true));
                if (st.mode != LightMode::White) out.set(2, DpValue::string("white"));
                out.set(4, DpValue::integer(fromPct(c.value, legacy_light::kTempMin, legacy_light::kTempMax)));
                return true;
            case CommandType::SetWhiteMode:
                if (!st.power) out.set(1, DpValue::boolean(true));
                out.set(2, DpValue::string("white"));
                return true;
            case CommandType::SetColor: {
                if (!st.power) out.set(1, DpValue::boolean(true));
                if (st.mode != LightMode::Colour) out.set(2, DpValue::string("colour"));
                const int32_t v = c.value > 0 ? c.value : (st.value > 0 ? st.value : 100);
                out.set(5, DpValue::string(legacy_light::encodeColour(c.hue % 360, sat255(c.saturation), colourValue(v))));
                return true;
            }
            default:
                return false;
        }
    }
};

// ============================================================ Generic fan
//
// Every datapoint comes from per-device ProfileParams, populated only after
// the real device has been inspected (docs/device-profiles.md). Unmapped
// functions are simply not exposed.
class GenericFanProfile : public IProfile {
public:
    const char* id() const override { return "tuya-fan-generic"; }
    DeviceType deviceType() const override { return DeviceType::Fan; }

    uint32_t capabilities(const ProfileParams& p) const override {
        uint32_t c = 0;
        if (p.dpPower) c |= cap::Power;
        if (p.dpSpeed && speedCount(p) > 0) c |= cap::FanSpeed;
        if (p.dpOscillation) c |= cap::Oscillation;
        if (p.dpMode && p.modes.count) c |= cap::FanMode;
        if (p.dpTimer && p.timers.count) c |= cap::Timer;
        return c;
    }

    static uint8_t speedCount(const ProfileParams& p) {
        if (p.speedIsEnum) return p.speeds.count;
        int32_t n = int32_t(p.speedMax) - int32_t(p.speedMin) + 1;
        return uint8_t(clampi(n, 0, 32));
    }

    bool applyDps(const Dps& dps, const ProfileParams& p, DeviceState& st) const override {
        bool changed = false;
        const DpValue* v;
        if (p.dpPower && (v = dps.get(p.dpPower)) && v->type == DpValue::Type::Bool) {
            changed |= setIfChanged(st.power, v->b);
            if (!st.known) { st.known = true; changed = true; }
        }
        if (p.dpSpeed && (v = dps.get(p.dpSpeed))) {
            int idx = -1;
            if (p.speedIsEnum && v->type == DpValue::Type::String) {
                idx = enumIndex(p.speeds, v->s);
            } else if (!p.speedIsEnum && v->type == DpValue::Type::Int) {
                idx = v->i - p.speedMin;
            } else if (!p.speedIsEnum && v->type == DpValue::Type::String) {
                idx = atoi(v->s.c_str()) - p.speedMin;  // some fans report "3"
            }
            if (idx >= 0 && idx < speedCount(p)) changed |= setIfChanged(st.fanSpeed, uint8_t(idx + 1));
        }
        if (p.dpOscillation && (v = dps.get(p.dpOscillation)) && v->type == DpValue::Type::Bool) {
            changed |= setIfChanged(st.oscillation, v->b);
        }
        if (p.dpMode && (v = dps.get(p.dpMode)) && v->type == DpValue::Type::String) {
            int idx = enumIndex(p.modes, v->s);
            if (idx >= 0) changed |= setIfChanged(st.fanMode, uint8_t(idx));
        }
        if (p.dpTimer && (v = dps.get(p.dpTimer)) && v->type == DpValue::Type::String) {
            int idx = enumIndex(p.timers, v->s);
            if (idx >= 0) changed |= setIfChanged(st.timer, uint8_t(idx));
        }
        return changed;
    }

    bool buildDps(const DeviceCommand& c, const ProfileParams& p, const DeviceState& st, Dps& out) const override {
        switch (c.type) {
            case CommandType::SetPower:
            case CommandType::TogglePower:
                if (!p.dpPower) return false;
                out.set(p.dpPower, DpValue::boolean(c.type == CommandType::TogglePower ? !st.power : c.value != 0));
                return true;
            case CommandType::SetFanSpeed: {
                const uint8_t n = speedCount(p);
                if (!p.dpSpeed || c.value < 1 || c.value > n) return false;
                if (p.speedIsEnum) {
                    out.set(p.dpSpeed, DpValue::string(p.speeds.values[c.value - 1]));
                } else {
                    out.set(p.dpSpeed, DpValue::integer(p.speedMin + c.value - 1));
                }
                return true;
            }
            case CommandType::SetOscillation:
                if (!p.dpOscillation) return false;
                out.set(p.dpOscillation, DpValue::boolean(c.value != 0));
                return true;
            case CommandType::SetFanMode:
                if (!p.dpMode || c.value < 0 || c.value >= p.modes.count) return false;
                out.set(p.dpMode, DpValue::string(p.modes.values[c.value]));
                return true;
            case CommandType::SetTimer:
                if (!p.dpTimer || c.value < 0 || c.value >= p.timers.count) return false;
                out.set(p.dpTimer, DpValue::string(p.timers.values[c.value]));
                return true;
            default:
                return false;
        }
    }
};

// ============================================================ Generic switch / plug
class GenericSwitchProfile : public IProfile {
public:
    const char* id() const override { return "tuya-switch-generic"; }
    DeviceType deviceType() const override { return DeviceType::Switch; }
    uint32_t capabilities(const ProfileParams&) const override { return cap::Power; }
    static uint16_t dp(const ProfileParams& p) { return p.dpPower ? p.dpPower : 1; }

    bool applyDps(const Dps& dps, const ProfileParams& p, DeviceState& st) const override {
        const DpValue* v = dps.get(dp(p));
        if (!v || v->type != DpValue::Type::Bool) return false;
        bool changed = setIfChanged(st.power, v->b);
        if (!st.known) { st.known = true; changed = true; }
        return changed;
    }
    bool buildDps(const DeviceCommand& c, const ProfileParams& p, const DeviceState& st, Dps& out) const override {
        if (c.type == CommandType::SetPower) { out.set(dp(p), DpValue::boolean(c.value != 0)); return true; }
        if (c.type == CommandType::TogglePower) { out.set(dp(p), DpValue::boolean(!st.power)); return true; }
        return false;
    }
};

// ============================================================ Shelly switch / plug
//
// Shelly devices are not Tuya, but ShellySession reports their status as the
// virtual datapoints defined in drivers/shelly/ShellyApi.h, so the same
// optimistic-update machinery applies:
//   1 output (bool)   2 power (0.1 W)   3 voltage (0.1 V)   4 current (mA)   5 energy (Wh)
class ShellySwitchProfile : public IProfile {
public:
    const char* id() const override { return "shelly-switch"; }
    DeviceType deviceType() const override { return DeviceType::Plug; }
    uint32_t capabilities(const ProfileParams&) const override { return cap::Power | cap::PowerMeter; }

    bool applyDps(const Dps& dps, const ProfileParams&, DeviceState& st) const override {
        bool changed = false;
        const DpValue* v = dps.get(1);
        if (v && v->type == DpValue::Type::Bool) {
            changed |= setIfChanged(st.power, v->b);
            if (!st.known) { st.known = true; changed = true; }
        }
        if ((v = dps.get(2)) && v->type == DpValue::Type::Int) {
            changed |= setIfChanged(st.hasMeter, true);
            changed |= setIfChanged(st.powerDw, uint32_t(v->i < 0 ? 0 : v->i));
        }
        if ((v = dps.get(3)) && v->type == DpValue::Type::Int) changed |= setIfChanged(st.voltageDv, uint16_t(v->i));
        if ((v = dps.get(4)) && v->type == DpValue::Type::Int) changed |= setIfChanged(st.currentMa, uint16_t(v->i));
        if ((v = dps.get(5)) && v->type == DpValue::Type::Int) changed |= setIfChanged(st.energyWh, uint32_t(v->i));
        return changed;
    }
    bool buildDps(const DeviceCommand& c, const ProfileParams&, const DeviceState& st, Dps& out) const override {
        if (c.type == CommandType::SetPower) { out.set(1, DpValue::boolean(c.value != 0)); return true; }
        if (c.type == CommandType::TogglePower) { out.set(1, DpValue::boolean(!st.power)); return true; }
        return false;
    }
};

// ============================================================ IR remote
//
// Learned infrared buttons (TV, soundbar...). IR is send-only: there is no
// state to read back, so applyDps never changes anything and DeviceManager
// sends buttons directly instead of building datapoints.
class IrRemoteProfile : public IProfile {
public:
    const char* id() const override { return "ir-remote"; }
    DeviceType deviceType() const override { return DeviceType::Remote; }
    uint32_t capabilities(const ProfileParams&) const override { return cap::IrButtons; }
    bool applyDps(const Dps&, const ProfileParams&, DeviceState&) const override { return false; }
    bool buildDps(const DeviceCommand&, const ProfileParams&, const DeviceState&, Dps&) const override { return false; }
};

const LegacyLightProfile kLegacyLight;
const ShellySwitchProfile kShellySwitch;
const IrRemoteProfile kIrRemote;
const GenericFanProfile kGenericFan;
const GenericSwitchProfile kGenericSwitch;

const IProfile* findProfile(const char* id) {
    if (!id) return nullptr;
    const IProfile* all[] = {&kLegacyLight, &kGenericFan, &kGenericSwitch, &kShellySwitch, &kIrRemote};
    for (const IProfile* p : all) {
        if (!strcmp(p->id(), id)) return p;
    }
    if (!strcmp(id, "tuya-light-v1")) return &kLegacyLight;  // alias
    return nullptr;
}

bool productPreset(const char* productKey, ProfileParams& p) {
    if (!productKey) return false;
    if (!strcmp(productKey, "c85duuajuaqjvjaj")) {
        // OmniBreeze tower fan (Costco), protocol 3.4. Verified 2026-11-28 by
        // observing Smart Life changes: DP1 power, DP3 speed 1-4, DP5 oscillation,
        // DP2 mode "0" Normal / "1" Natural / "2" Sleep / "3" Auto.
        // Also reported, not mapped yet: DP13 bool, DP15 bool (off in Sleep; likely display),
        // DP21 room temp (F), DP22 timer.
        p = ProfileParams();
        p.dpPower = 1;
        p.dpSpeed = 3;
        p.speedIsEnum = false;
        p.speedMin = 1;
        p.speedMax = 4;
        p.dpOscillation = 5;
        p.dpMode = 2;
        static const char* const kModes[][2] = {{"0", "Normal"}, {"1", "Natural"}, {"2", "Sleep"}, {"3", "Auto"}};
        for (const auto& m : kModes) {
            copyStr(p.modes.values[p.modes.count], m[0]);
            copyStr(p.modes.labels[p.modes.count], m[1]);
            ++p.modes.count;
        }
        return true;
    }
    return false;
}

const char* profileList() { return "feit-rgbw-v1,tuya-fan-generic,tuya-switch-generic,shelly-switch,ir-remote"; }

}  // namespace profiles
}  // namespace hd
