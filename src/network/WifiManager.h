// Home Deck — station-mode Wi-Fi with automatic reconnection.
//
// Runs on the network task. Never blocks; startup does not wait for Wi-Fi,
// internet access or NTP.
//
// New credentials from the on-screen setup are *tried* first and only saved
// once the connection succeeds; a wrong password is reported and the previous
// configuration is restored.
#pragma once

#include <cstdint>
#include <string>

namespace hd {

class WifiManager {
public:
    enum class TrialResult : uint8_t { Pending, Connected, WrongPassword, NotFound, Failed };

    void begin();        // loads credentials from WifiStore
    void reconfigure();  // reload stored credentials and reconnect
    void loop(uint32_t nowMs);

    // Starts a trial connection with unsaved credentials.
    void tryCredentials(const char* ssid, const char* password);
    // Returns the trial outcome once (Pending while in progress or idle).
    TrialResult takeTrialResult();
    bool trialActive() const { return trial_; }

    // Stops connection attempts briefly so a scan can run (scans fail while
    // the radio is busy connecting).
    void prepareForScan(uint32_t nowMs);

    bool configured() const { return !ssid_.empty(); }
    bool connected() const { return connected_; }
    bool changed() { bool c = changed_; changed_ = false; return c; }
    int8_t rssi() const;
    std::string ip() const;
    const std::string& ssid() const { return ssid_; }
    const char* lastError() const { return lastError_; }

private:
    void connect(uint32_t now);
    void finishTrial(TrialResult r, uint32_t now);
    static const char* describe(uint8_t reason);

    std::string ssid_;
    std::string pass_;
    bool connected_ = false;
    bool changed_ = false;
    bool timeStarted_ = false;
    uint32_t lastAttempt_ = 0;
    uint32_t pausedUntil_ = 0;
    uint32_t seenDisconnects_ = 0;
    uint8_t authFailures_ = 0;   // consecutive, for stored credentials
    char lastError_[40] = {};

    // Trial state
    bool trial_ = false;
    std::string trialSsid_;
    std::string trialPass_;
    uint32_t trialStarted_ = 0;
    uint8_t trialAuthFails_ = 0;
    uint8_t trialNotFound_ = 0;
    uint8_t trialOther_ = 0;
    TrialResult trialResult_ = TrialResult::Pending;
};

}  // namespace hd
