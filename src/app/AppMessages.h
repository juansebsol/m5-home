// Home Deck — messages exchanged between the UI task and the network task.
//
// UI → network: AppRequest (device commands, scenes, config reloads).
// Network → UI: AppEvent (state snapshots, command/scene outcomes, Wi-Fi).
// Both are plain structs copied through FreeRTOS queues; neither task ever
// touches the other's data directly.
#pragma once

#include <cstdint>

#include "devices/DeviceTypes.h"

namespace hd {

enum class RequestKind : uint8_t { Device, RunScene, ReloadConfig, WifiReconnect, Diagnostics, Discovered };

struct AppRequest {
    RequestKind kind = RequestKind::Device;
    DeviceCommand cmd;
    char sceneId[16] = {};
};

enum class EventKind : uint8_t {
    DeviceState,    // index + id + state
    CommandResult,  // token, ok, text
    SceneResult,    // ok, text
    Wifi,           // ok = connected, value = rssi, text = ip/ssid
    DevicesLoaded,  // value = device count
};

struct AppEvent {
    EventKind kind = EventKind::DeviceState;
    uint8_t index = 0;
    bool ok = false;
    int32_t value = 0;
    uint32_t token = 0;
    char deviceId[kIdLen] = {};
    DeviceState state;
    char text[56] = {};
};

// Token namespaces: UI tokens count up from 1; scene tokens set the top bit.
constexpr uint32_t kSceneTokenFlag = 0x80000000u;

}  // namespace hd
