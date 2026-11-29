#include "network/WifiManager.h"

#include <WiFi.h>
#include <esp_sntp.h>

#include <cstring>

#include "core/Log.h"
#include "storage/Storage.h"

namespace hd {

namespace {

// Written from the Arduino Wi-Fi event task, read from the network task.
volatile uint8_t gLastReason = 0;
volatile uint32_t gDisconnects = 0;

bool isAuthFailure(uint8_t r) {
    return r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
           r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_AUTH_EXPIRE || r == 14 /* MIC failure */;
}

bool isNotFound(uint8_t r) {
    return r == WIFI_REASON_NO_AP_FOUND || r == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD;
}

constexpr uint32_t kTrialTimeoutMs = 22000;

void wipe(std::string& s) {
    for (char& ch : s) ch = '\0';
    s.clear();
}

}  // namespace

const char* WifiManager::describe(uint8_t r) {
    if (isAuthFailure(r)) return "Incorrect Wi-Fi password";
    if (isNotFound(r)) return "Network not found";
    return "Couldn't connect";
}

void WifiManager::begin() {
    WiFi.persistent(false);  // credentials live in our own store
    WiFi.onEvent(
        [](arduino_event_id_t, arduino_event_info_t info) {
            gLastReason = info.wifi_sta_disconnected.reason;
            gDisconnects = gDisconnects + 1;
        },
        ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname("home-deck");
    WiFi.setAutoReconnect(false);  // we drive reconnection (with backoff) ourselves
    WiFi.setSleep(false);          // lowest latency for pushes from devices
    reconfigure();
}

void WifiManager::reconfigure() {
    WifiStore::load(ssid_, pass_);
    WiFi.disconnect(false, false);
    connected_ = false;
    changed_ = true;
    authFailures_ = 0;
    lastError_[0] = '\0';
    pausedUntil_ = 0;
    if (ssid_.empty()) {
        HD_LOG("WIFI", "No Wi-Fi credentials stored");
        return;
    }
    connect(millis());
}

void WifiManager::connect(uint32_t now) {
    HD_LOG("WIFI", "Connecting to \"%s\"", ssid_.c_str());
    seenDisconnects_ = gDisconnects;
    WiFi.begin(ssid_.c_str(), pass_.c_str());
    lastAttempt_ = now;
}

void WifiManager::prepareForScan(uint32_t now) {
    if (connected_) return;  // scanning works fine while associated
    WiFi.disconnect(false, false);
    pausedUntil_ = now + 60000;  // give the user time to pick a network
}

void WifiManager::tryCredentials(const char* ssid, const char* password) {
    trial_ = true;
    trialResult_ = TrialResult::Pending;
    trialSsid_ = ssid ? ssid : "";
    trialPass_ = password ? password : "";
    trialStarted_ = millis();
    trialAuthFails_ = trialNotFound_ = trialOther_ = 0;
    pausedUntil_ = 0;
    HD_LOG("WIFI", "Trying \"%s\"", trialSsid_.c_str());
    WiFi.disconnect(false, false);
    connected_ = false;
    changed_ = true;
    seenDisconnects_ = gDisconnects;
    WiFi.begin(trialSsid_.c_str(), trialPass_.c_str());
    lastAttempt_ = trialStarted_;
}

WifiManager::TrialResult WifiManager::takeTrialResult() {
    TrialResult r = trialResult_;
    if (r != TrialResult::Pending) trialResult_ = TrialResult::Pending;
    return r;
}

void WifiManager::finishTrial(TrialResult r, uint32_t now) {
    trial_ = false;
    trialResult_ = r;
    if (r == TrialResult::Connected) {
        WifiStore::save(trialSsid_.c_str(), trialPass_.c_str());
        ssid_ = trialSsid_;
        pass_ = trialPass_;
        authFailures_ = 0;
        lastError_[0] = '\0';
        HD_LOG("WIFI", "Credentials for \"%s\" verified and saved", ssid_.c_str());
    } else {
        HD_LOG("WIFI", "Trial for \"%s\" failed: %s", trialSsid_.c_str(),
               r == TrialResult::WrongPassword ? "wrong password"
               : r == TrialResult::NotFound    ? "network not found"
                                               : "no connection");
        WiFi.disconnect(false, false);
        // Back to the previous configuration (if any), after the user had a chance to retry.
        if (!ssid_.empty()) {
            pausedUntil_ = now + 30000;
        }
    }
    wipe(trialPass_);
}

void WifiManager::loop(uint32_t now) {
    const bool up = WiFi.status() == WL_CONNECTED;
    const bool newDisconnect = gDisconnects != seenDisconnects_;
    const uint8_t reason = gLastReason;
    if (newDisconnect) seenDisconnects_ = gDisconnects;

    if (up != connected_) {
        connected_ = up;
        changed_ = true;
        if (up) {
            HD_LOG("WIFI", "Connected: ip=%s rssi=%d dBm channel=%d", WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                   WiFi.channel());
            authFailures_ = 0;
            lastError_[0] = '\0';
            if (!timeStarted_) {
                // Opportunistic, non-blocking time sync. Local control never depends on it.
                esp_sntp_servermode_dhcp(1);
                configTime(0, 0, "pool.ntp.org", "time.google.com");
                timeStarted_ = true;
            }
        } else {
            HD_LOG("WIFI", "Disconnected (reason %u)", reason);
        }
    }

    // ---- trial connection (unsaved credentials)
    if (trial_) {
        if (up) {
            finishTrial(TrialResult::Connected, now);
            return;
        }
        if (newDisconnect) {
            HD_LOG("WIFI", "Trial attempt failed (reason %u)", reason);
            if (isAuthFailure(reason)) {
                ++trialAuthFails_;
            } else if (isNotFound(reason)) {
                ++trialNotFound_;
            } else {
                ++trialOther_;
            }
            // Handshake timeouts can be spurious; require two before blaming the password.
            if (trialAuthFails_ >= 2) {
                finishTrial(TrialResult::WrongPassword, now);
                return;
            }
            if (trialNotFound_ >= 3) {
                finishTrial(TrialResult::NotFound, now);
                return;
            }
            seenDisconnects_ = gDisconnects;
            WiFi.begin(trialSsid_.c_str(), trialPass_.c_str());
            lastAttempt_ = now;
        }
        if (now - trialStarted_ > kTrialTimeoutMs) {
            finishTrial(trialAuthFails_ ? TrialResult::WrongPassword : TrialResult::Failed, now);
        }
        return;
    }

    // ---- stored credentials
    if (ssid_.empty() || up) return;
    if (newDisconnect) {
        snprintf(lastError_, sizeof(lastError_), "%s", describe(reason));
        if (isAuthFailure(reason)) ++authFailures_;
    }
    if (int32_t(now - pausedUntil_) < 0) return;
    // Retry quickly at first; slow down when the password keeps being rejected.
    const uint32_t interval = authFailures_ >= 3 ? 60000 : (authFailures_ ? 15000 : 8000);
    if (now - lastAttempt_ > interval) {
        WiFi.disconnect(false, false);
        connect(now);
    }
}

int8_t WifiManager::rssi() const { return connected_ ? int8_t(WiFi.RSSI()) : 0; }

std::string WifiManager::ip() const { return connected_ ? std::string(WiFi.localIP().toString().c_str()) : std::string(); }

}  // namespace hd
