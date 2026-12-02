// Home Deck — protocol-independent device model.
//
// The UI only ever sees these types: capabilities decide which controls are
// shown, DeviceState carries normalised values (0-100 %, hue degrees, speed
// index) and DeviceCommand expresses intent. Protocol drivers and profiles
// translate to and from wire formats.
//
// All structs are trivially copyable so they can travel through FreeRTOS queues.
#pragma once

#include <cstddef>
#include <cstdint>

namespace hd {

constexpr size_t kMaxDevices = 16;
constexpr size_t kIdLen = 32;       // Tuya IDs are 20-22 chars
constexpr size_t kNameLen = 24;
constexpr size_t kHostLen = 40;
constexpr size_t kProfileLen = 24;
constexpr size_t kMaxEnum = 8;
constexpr size_t kEnumValueLen = 16;

enum class DeviceType : uint8_t { Unknown, Light, Fan, Plug, Switch, Sensor, Remote };
enum class DriverType : uint8_t { TuyaLAN, HTTP, MQTT, Shelly, IR };
enum class ConnectionState : uint8_t { Unknown, Discovering, Connecting, Online, Offline, AuthError, Error };
enum class LightMode : uint8_t { Unknown, White, Colour, Scene, Music };

// Capability bits.
namespace cap {
constexpr uint32_t Power = 1u << 0;
constexpr uint32_t Brightness = 1u << 1;
constexpr uint32_t ColorTemp = 1u << 2;
constexpr uint32_t Color = 1u << 3;
constexpr uint32_t FanSpeed = 1u << 4;
constexpr uint32_t Oscillation = 1u << 5;
constexpr uint32_t FanMode = 1u << 6;
constexpr uint32_t Timer = 1u << 7;
constexpr uint32_t PowerMeter = 1u << 8;  // watts, volts, amps, energy
constexpr uint32_t IrButtons = 1u << 9;   // learned infrared buttons
}  // namespace cap

// Raw device values for an enumerated datapoint, plus display labels.
struct EnumMapping {
    uint8_t count = 0;
    char values[kMaxEnum][kEnumValueLen] = {};
    char labels[kMaxEnum][kEnumValueLen] = {};
};

// Per-device datapoint mapping for configurable ("generic") profiles. Fixed
// profiles such as feit-rgbw-v1 ignore it. A DP of 0 means "not supported".
struct ProfileParams {
    uint16_t dpPower = 0;
    uint16_t dpSpeed = 0;
    uint16_t dpOscillation = 0;
    uint16_t dpMode = 0;
    uint16_t dpTimer = 0;
    bool speedIsEnum = false;  // string values from `speeds`, else integer range
    int16_t speedMin = 1;
    int16_t speedMax = 3;
    EnumMapping speeds;  // when speedIsEnum
    EnumMapping modes;
    EnumMapping timers;
};

// Non-secret persistent configuration. The local key lives in the
// credential store, referenced by `credentialRef`.
struct DeviceConfig {
    char id[kIdLen] = {};       // authoritative identity (Tuya device ID / Shelly device ID)
    char name[kNameLen] = {};
    char room[kNameLen] = {};
    DeviceType type = DeviceType::Unknown;
    DriverType driver = DriverType::TuyaLAN;
    char host[kHostLen] = {};   // last known IP — a cache, not identity
    uint16_t port = 6668;
    char protocolVersion[6] = {};  // Tuya "3.1"/"3.3"/"3.4"; Shelly generation "1"/"2"/...
    char profile[kProfileLen] = {};
    char credentialRef[kIdLen] = {};
    ProfileParams params;
};

struct DeviceState {
    ConnectionState connection = ConnectionState::Unknown;
    bool known = false;   // at least one real status received
    bool power = false;
    uint8_t brightness = 0;  // 0-100 %
    uint8_t colorTemp = 0;   // 0 = warmest, 100 = coolest
    LightMode mode = LightMode::Unknown;
    uint16_t hue = 0;        // 0-359
    uint8_t saturation = 0;  // 0-100
    uint8_t value = 0;       // 0-100
    uint8_t fanSpeed = 0;    // 1..N, 0 = unknown
    bool oscillation = false;
    uint8_t fanMode = 0;     // index into params.modes
    uint8_t timer = 0;       // index into params.timers
    bool hasMeter = false;   // power metering reported (plugs)
    uint32_t powerDw = 0;    // 0.1 W
    uint16_t voltageDv = 0;  // 0.1 V
    uint16_t currentMa = 0;
    uint32_t energyWh = 0;   // lifetime total reported by the device
    uint8_t pending = 0;     // commands in flight
    uint16_t latencyMs = 0;  // last command round trip
    uint32_t lastSeenMs = 0; // millis() of last successful exchange
    char lastError[40] = {};
};

enum class CommandType : uint8_t {
    SetPower,
    TogglePower,
    SetBrightness,   // value 0-100
    SetColorTemp,    // value 0-100
    SetColor,        // hue, saturation, value
    SetWhiteMode,
    SetFanSpeed,     // value 1..N
    SetOscillation,  // value 0/1
    SetFanMode,      // value index
    SetTimer,        // value index
    Refresh,
    Rediscover,
    SendIr,          // value = learned button index
};

struct DeviceCommand {
    char deviceId[kIdLen] = {};
    CommandType type = CommandType::Refresh;
    int32_t value = 0;
    uint16_t hue = 0;
    uint8_t saturation = 0;
    uint32_t token = 0;  // correlates results with UI requests / scenes
};

const char* toString(DeviceType t);
const char* toString(ConnectionState s);
const char* toString(LightMode m);
DeviceType deviceTypeFromString(const char* s);

// Bounded, always-terminated string copy.
void copyStr(char* dst, size_t cap, const char* src);
template <size_t N>
inline void copyStr(char (&dst)[N], const char* src) {
    copyStr(dst, N, src);
}

}  // namespace hd
