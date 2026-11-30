// Home Deck — Shelly local HTTP API (pure functions, host-tested).
//
// Shelly devices are local-first: they announce themselves over mDNS and
// accept plain HTTP on port 80 without a key (unless the owner set a password).
//
//   Gen1:  GET /shelly  -> {"type":..,"auth":..}        (no "gen" field)
//          GET /status  -> relays[n].ison, meters[n].power/total (watt-minutes)
//          GET /relay/N?turn=on|off
//   Gen2+: GET /shelly  -> {"id","name","model","gen","app","auth_en"}
//          GET /rpc/Switch.GetStatus?id=N -> output, apower, voltage, current, aenergy.total (Wh)
//          GET /rpc/Switch.Set?id=N&on=true|false
//
// Gen2, Gen3 and Gen4 share the same RPC API.
//
// Device state is carried through the profile layer as "virtual datapoints"
// (see kDp*), so Shelly devices reuse DeviceManager's optimistic-update and
// rollback logic unchanged.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "devices/DeviceTypes.h"
#include "drivers/tuya/TuyaProtocol.h"

namespace hd {
namespace shelly {

// Virtual datapoints exchanged with the "shelly-switch" profile.
constexpr uint16_t kDpOutput = 1;   // bool
constexpr uint16_t kDpPower = 2;    // int, 0.1 W
constexpr uint16_t kDpVoltage = 3;  // int, 0.1 V
constexpr uint16_t kDpCurrent = 4;  // int, mA
constexpr uint16_t kDpEnergy = 5;   // int, Wh

struct Info {
    char id[kIdLen] = {};     // e.g. "shellyplugus-a0a3b3b8f200" (Gen2+); empty for Gen1
    char name[kNameLen] = {}; // owner-set name, may be empty
    char model[24] = {};      // e.g. "SNPL-00116US" or Gen1 "SHPLG-U1"
    char app[20] = {};        // e.g. "PlugUS" (Gen2+)
    uint8_t gen = 0;          // 1, 2, 3, 4
    bool authEnabled = false;
};

struct Status {
    bool output = false;
    bool hasMeter = false;
    uint32_t powerDw = 0;    // 0.1 W
    uint16_t voltageDv = 0;  // 0.1 V, 0 when not reported
    uint16_t currentMa = 0;
    uint32_t energyWh = 0;
};

struct HttpResponse {
    int status = 0;
    const char* body = nullptr;
    size_t bodyLen = 0;
};

// Splits a complete HTTP/1.x response (headers + body). Returns false if malformed.
bool parseHttpResponse(const char* data, size_t len, HttpResponse& out);

bool parseInfo(const char* json, size_t len, Info& out);
// Parses Switch.GetStatus (gen >= 2) or /status (gen 1) for `channel`.
bool parseStatus(const char* json, size_t len, uint8_t gen, uint8_t channel, Status& out);
// Parses the reply to a switch command; true when the device accepted it.
bool parseSetReply(const char* json, size_t len, uint8_t gen);

std::string statusPath(uint8_t gen, uint8_t channel);
std::string setPath(uint8_t gen, uint8_t channel, bool on);
std::string buildGet(const char* host, const std::string& path);

// "PlugUS" -> "Shelly Plug US"; falls back to the model code.
std::string friendlyModel(const Info& info);
DeviceType deviceTypeFor(const Info& info);

void toDps(const Status& s, tuya::Dps& out);

}  // namespace shelly
}  // namespace hd
