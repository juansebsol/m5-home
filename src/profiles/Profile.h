// Home Deck — device profiles.
//
// A profile maps a device family's Tuya datapoints (DPS) to the normalised
// DeviceState / DeviceCommand model. Profiles are pure functions over data so
// they are unit-tested on host with recorded DPS payloads.
#pragma once

#include "devices/DeviceTypes.h"
#include "drivers/tuya/TuyaProtocol.h"

namespace hd {
namespace profiles {

class IProfile {
public:
    virtual ~IProfile() = default;
    virtual const char* id() const = 0;
    virtual DeviceType deviceType() const = 0;
    virtual uint32_t capabilities(const ProfileParams& p) const = 0;

    // Updates `state` from a full or partial DPS report. Returns true when a
    // user-visible field changed.
    virtual bool applyDps(const tuya::Dps& dps, const ProfileParams& p, DeviceState& state) const = 0;

    // Translates a command into the DPS writes that implement it, given the
    // current state (e.g. brightness in colour mode lives in the colour DP).
    // Returns false when the command is unsupported by this device.
    virtual bool buildDps(const DeviceCommand& cmd, const ProfileParams& p, const DeviceState& current,
                          tuya::Dps& out) const = 0;
};

// Returns nullptr for unknown profile IDs.
const IProfile* findProfile(const char* id);
// Comma-separated list of known profile IDs (for diagnostics / provisioning).
const char* profileList();

// Datapoint mappings verified on real hardware, keyed by Tuya product key.
// Returns true and fills `params` when the product is known.
bool productPreset(const char* productKey, ProfileParams& params);

// Shared helpers (exposed for tests).
namespace legacy_light {
// Feit / Tuya "type A" bulb colour string: "rrggbb0hhhssvv".
bool parseColour(const std::string& s, uint16_t& hue, uint8_t& sat255, uint8_t& val255);
std::string encodeColour(uint16_t hue, uint8_t sat255, uint8_t val255);
uint8_t brightnessToPercent(int32_t raw);
int32_t percentToBrightness(uint8_t pct);
}  // namespace legacy_light

void hsvToRgb(uint16_t hue, uint8_t sat255, uint8_t val255, uint8_t& r, uint8_t& g, uint8_t& b);

}  // namespace profiles
}  // namespace hd
