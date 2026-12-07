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

enum class RequestKind : uint8_t {
    Device, RunScene, ReloadConfig, WifiReconnect, Diagnostics, Discovered, WifiScan, WifiTry, ListDiscovered,
    ShellyScan,  // find Shelly devices (mDNS) and read their name/state
    ShellyTest,  // switch a not-yet-added Shelly: index into shellyFound(), on
    IrLearn,     // listen for a remote button (all ports until the IR unit is found)
    IrCancel,
    IrTest,      // send the last captured signal (before it is saved)
    IrSelfTest,  // diagnostics: send the last capture and listen for its reflection
};

struct AppRequest {
    RequestKind kind = RequestKind::Device;
    DeviceCommand cmd;
    char sceneId[16] = {};
    char ssid[33] = {};      // WifiTry
    char password[65] = {};  // WifiTry (wiped by the network task after use)
    uint8_t index = 0;       // ShellyTest
    bool on = false;         // ShellyTest
};

enum class EventKind : uint8_t {
    DeviceState,    // index + id + state
    CommandResult,  // token, ok, text
    SceneResult,    // ok, text
    Wifi,           // ok = connected, value = rssi, text = ip/ssid
    DevicesLoaded,  // value = device count
    WifiScanDone,   // value = number of networks (or < 0 on failure)
    WifiTryResult,  // ok, text = reason on failure
    DiscoveredList, // value = number of devices in Application::discovered()
    ImportUpdate,   // Smart Life import phase changed (see smartLifeImport())
    ShellyScanDone, // value = number of devices in Application::shellyFound() (< 0: no network)
    ShellyTestDone, // index into shellyFound(), ok, text = reason on failure
    IrLearned,      // ok = captured (Application::irCapture()), text = description or reason
    IrTestDone,     // ok, text = reason on failure
    Voice,          // voice build: a Listen (index 0) or teaching take (index 1) changed; see voice::service()
};

// Wi-Fi scan results, written by the network task before it posts
// WifiScanDone and read by the UI task after receiving it.
struct ScannedNetwork {
    char ssid[33] = {};
    int8_t rssi = 0;
    bool secured = false;
};
constexpr int kMaxScannedNetworks = 16;

// Tuya devices heard on the LAN (discovery beacons), same hand-off pattern.
struct DiscoveredDevice {
    char id[32] = {};
    char ip[16] = {};
    char version[6] = {};
    char productKey[24] = {};
    uint32_t ageMs = 0;
};
constexpr int kMaxDiscovered = 24;

// Shelly devices found by ShellyScan, same hand-off pattern.
struct ShellyFound {
    char id[kIdLen] = {};
    char ip[16] = {};
    char name[kNameLen] = {};  // owner-set name on the device, may be empty
    char model[28] = {};       // friendly, e.g. "Shelly Plug US"
    uint8_t gen = 0;
    DeviceType type = DeviceType::Plug;
    bool authEnabled = false;
    bool statusOk = false;
    bool output = false;
    bool hasMeter = false;
    uint32_t powerDw = 0;  // 0.1 W
};
constexpr int kMaxShelly = 12;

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
