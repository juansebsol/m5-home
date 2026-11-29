// Home Deck — station-mode Wi-Fi with automatic reconnection.
//
// Runs on the network task. Never blocks; startup does not wait for Wi-Fi,
// internet access or NTP.
#pragma once

#include <cstdint>
#include <string>

namespace hd {

class WifiManager {
public:
    void begin();               // loads credentials from WifiStore
    void reconfigure();         // reload credentials and reconnect
    void loop(uint32_t nowMs);

    bool configured() const { return !ssid_.empty(); }
    bool connected() const { return connected_; }
    bool changed() { bool c = changed_; changed_ = false; return c; }
    int8_t rssi() const;
    std::string ip() const;
    const std::string& ssid() const { return ssid_; }

private:
    void connect();
    std::string ssid_;
    std::string pass_;
    bool connected_ = false;
    bool changed_ = false;
    bool timeStarted_ = false;
    uint32_t lastAttempt_ = 0;
    uint32_t disconnectedSince_ = 0;
};

}  // namespace hd
