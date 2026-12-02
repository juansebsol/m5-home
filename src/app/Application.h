// Home Deck — application wiring and task model.
//
//   UI task (Arduino loop, core 1): M5Unified input, LVGL rendering, serial
//     provisioning, hardware feedback. Owns the UI model.
//   Network task (core 0): Wi-Fi, discovery, all device sessions, scenes.
//
// The tasks communicate only through two FreeRTOS queues (AppRequest down,
// AppEvent up), so LVGL is only ever touched from the UI task and network I/O
// can never stall rendering or touch handling.
#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "app/AppMessages.h"
#include "drivers/ir/IrCodec.h"
#include "storage/ConfigCodec.h"

namespace hd {

// Snapshot of everything the UI renders, owned by the UI task.
struct UiModel {
    AppConfig* config = nullptr;  // PSRAM copy, refreshed on config changes
    DeviceState states[kMaxDevices];
    uint32_t caps[kMaxDevices] = {};
    bool wifiConfigured = false;
    bool wifiUp = false;
    int8_t rssi = 0;
    char ip[16] = {};
    char ssid[33] = {};
    char wifiError[40] = {};
    uint32_t configRevision = 0;
    int indexOf(const char* id) const;
};

class Application {
public:
    void begin();
    void loopUi();

    // ---- UI-task API ----
    uint32_t sendCommand(DeviceCommand cmd);  // returns the token
    void runScene(const char* sceneId);
    void reloadConfig();                       // re-read storage, rebuild devices + UI
    void reconnectWifi();
    void requestWifiScan();
    // Tries new credentials; they are saved only if the connection succeeds.
    void tryWifi(const char* ssid, const char* password);
    const ScannedNetwork* scanResults(int& count) const { count = scanCount_; return scan_; }
    void requestDiscovered();
    void postImportUpdate();  // any task
    const DiscoveredDevice* discovered(int& count) const { count = discCount_; return disc_; }
    void requestShellyScan();
    void testShelly(int index, bool on);
    const ShellyFound* shellyFound(int& count) const { count = shellyCount_; return shelly_; }
    void learnIr();
    void cancelIr();
    void testIrCapture();
    void irSelfTest();
    const ir::Signal& irCapture() const { return irCapture_; }
    char irPort() const { return irPort_; }  // 'A'/'B'/'C' once detected, else 0
    UiModel& model() { return model_; }

    // Diagnostics (any task).
    uint32_t droppedEvents() const { return dropped_; }
    void printNetworkDiagnostics();
    void printDiscovered();

private:
    static void networkTaskEntry(void* arg);
    void networkLoop();
    void handleRequest(const AppRequest& r);
    void post(const AppEvent& e);
    void applyEvent(const AppEvent& e);
    void refreshModelConfig();

    QueueHandle_t requests_ = nullptr;
    QueueHandle_t events_ = nullptr;
    UiModel model_;
    uint32_t nextToken_ = 1;
    ScannedNetwork scan_[kMaxScannedNetworks];
    int scanCount_ = 0;
    DiscoveredDevice disc_[kMaxDiscovered];
    int discCount_ = 0;
    ShellyFound shelly_[kMaxShelly];
    int shellyCount_ = 0;
    ir::Signal irCapture_;
    volatile char irPort_ = 0;
    void scanShelly();
    void runShellyTest(uint8_t index, bool on);
    volatile uint32_t dropped_ = 0;
    uint32_t lastUiMs_ = 0;
};

Application& app();

}  // namespace hd
