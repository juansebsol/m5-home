// Home Deck — one-time import of device names and local keys from a Smart
// Life account via Tuya's device-sharing QR sign-in.
//
// Used only while adding devices: everyday control never touches the cloud.
// The session is revoked after the import, no cloud tokens are persisted, and
// imported keys stay in RAM until the user chooses which devices to add.
//
// NOTE: Tuya only accepts client IDs it has issued for this flow. Home Deck
// uses the one Tuya issued to Home Assistant (as published in Home
// Assistant's tuya integration), so the Smart Life app shows the request as
// Home Assistant. See docs/provisioning.md.
#pragma once

#include <cstdint>

#include "devices/DeviceTypes.h"

namespace hd {

struct ImportedDevice {
    char id[32] = {};
    char name[kNameLen] = {};
    char key[17] = {};
    char category[8] = {};
    char product[32] = {};
    char home[kNameLen] = {};
};

class SmartLifeImport {
public:
    enum class Phase : uint8_t { Idle, RequestingQr, WaitingForScan, Fetching, Done, Failed };
    static constexpr int kMaxDevices = 24;
    using Notify = void (*)();

    // Starts the flow on a background task. `notify` is called (from that
    // task) whenever the phase changes.
    bool start(const char* userCode, Notify notify);
    void cancel();  // stops polling; results are discarded
    void wipe();    // erase imported keys from RAM

    Phase phase() const { return phase_; }
    const char* qrData() const { return qr_; }
    const char* error() const { return error_; }
    int count() const { return count_; }
    const ImportedDevice& device(int i) const { return devices_[i]; }

private:
    static void taskEntry(void* arg);
    void run();
    void setPhase(Phase p);
    void fail(const char* why);

    volatile Phase phase_ = Phase::Idle;
    volatile bool cancel_ = false;
    Notify notify_ = nullptr;
    char userCode_[24] = {};
    char qr_[96] = {};
    char error_[64] = {};
    ImportedDevice devices_[kMaxDevices];
    int count_ = 0;
};

SmartLifeImport& smartLifeImport();

}  // namespace hd
