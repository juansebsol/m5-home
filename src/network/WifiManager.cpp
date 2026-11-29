#include "network/WifiManager.h"

#include <WiFi.h>
#include <esp_sntp.h>

#include "core/Log.h"
#include "storage/Storage.h"

namespace hd {

void WifiManager::begin() {
    WiFi.persistent(false);  // credentials live in our own store
    WiFi.mode(WIFI_STA);
    WiFi.setHostname("home-deck");
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false);  // lowest latency for pushes from devices
    reconfigure();
}

void WifiManager::reconfigure() {
    WifiStore::load(ssid_, pass_);
    WiFi.disconnect(false, false);
    connected_ = false;
    changed_ = true;
    if (ssid_.empty()) {
        HD_LOG("WIFI", "No Wi-Fi credentials stored");
        return;
    }
    connect();
}

void WifiManager::connect() {
    HD_LOG("WIFI", "Connecting to \"%s\"", ssid_.c_str());
    WiFi.begin(ssid_.c_str(), pass_.c_str());
    lastAttempt_ = millis();
}

void WifiManager::loop(uint32_t now) {
    if (ssid_.empty()) return;
    const bool up = WiFi.status() == WL_CONNECTED;
    if (up != connected_) {
        connected_ = up;
        changed_ = true;
        if (up) {
            HD_LOG("WIFI", "Connected: ip=%s rssi=%d dBm channel=%d", WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                   WiFi.channel());
            if (!timeStarted_) {
                // Opportunistic, non-blocking time sync. Local control never depends on it.
                esp_sntp_servermode_dhcp(1);
                configTime(0, 0, "pool.ntp.org", "time.google.com");
                timeStarted_ = true;
            }
        } else {
            HD_LOG("WIFI", "Disconnected (status %d)", int(WiFi.status()));
            disconnectedSince_ = now;
        }
    }
    // The driver auto-reconnects; nudge it if it stays down.
    if (!up && now - lastAttempt_ > 20000) {
        HD_LOG("WIFI", "Retrying connection");
        WiFi.disconnect(false, false);
        connect();
    }
}

int8_t WifiManager::rssi() const { return connected_ ? int8_t(WiFi.RSSI()) : 0; }

std::string WifiManager::ip() const { return connected_ ? std::string(WiFi.localIP().toString().c_str()) : std::string(); }

}  // namespace hd
