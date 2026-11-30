// Home Deck — one Shelly device over its local HTTP API.
//
// Non-blocking, multiplexed on the network task like TuyaSession: each request
// is a short HTTP/1.0 GET over a fresh TCP connection (Shelly devices close
// after every reply). The device is polled every kPollMs so changes made in
// the Shelly app or at the plug show up within a couple of seconds; switch
// commands jump the queue and are followed by an immediate status read.
#pragma once

#include <cstdint>
#include <string>

#include "drivers/shelly/ShellyApi.h"
#include "network/SocketConnection.h"

namespace hd {
namespace shelly {

// Blocking GET for one-off use on the network task (discovery, testing before
// a device is added). Returns false on connection failure or timeout.
bool fetchBlocking(const char* ip, const std::string& path, int& httpStatus, std::string& body,
                   uint32_t timeoutMs = 2500);

class ShellySession {
public:
    static constexpr uint32_t kPollMs = 2000;
    static constexpr uint32_t kRequestTimeoutMs = 3000;

    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onShellyStatus(ShellySession& s, const Status& st) = 0;
        virtual void onShellyDone(ShellySession& s, uint32_t token, bool ok, uint32_t rttMs) = 0;
        virtual void onShellyLink(ShellySession& s) = 0;  // online/failure count changed
    };

    void setListener(Listener* l) { listener_ = l; }
    void setUserData(int v) { user_ = v; }
    int userData() const { return user_; }

    void configure(const char* host, uint8_t gen, uint8_t channel);
    void setHost(const char* host);
    const char* host() const { return host_; }
    void enable();
    void disable();

    // Only the latest pending command is kept (a newer tap replaces it).
    bool queueSet(bool on, uint32_t token);
    void queueRefresh() { refreshNow_ = true; }
    void loop(uint32_t nowMs);

    bool online() const { return online_; }
    uint8_t consecutiveFailures() const { return failures_; }
    const char* lastError() const { return lastError_; }

private:
    enum class Kind : uint8_t { None, Status, Set };
    enum class Phase : uint8_t { Idle, Connecting, Sending, Receiving };

    void start(Kind k, uint32_t nowMs);
    void finish(bool ok, uint32_t nowMs, const char* error);
    void handleResponse(uint32_t nowMs);

    Listener* listener_ = nullptr;
    int user_ = -1;
    bool enabled_ = false;
    char host_[40] = {};
    uint8_t gen_ = 2;
    uint8_t channel_ = 0;

    SocketConnection sock_;
    Kind kind_ = Kind::None;
    Phase phase_ = Phase::Idle;
    std::string tx_;
    size_t txOff_ = 0;
    std::string rx_;
    uint32_t startedMs_ = 0;

    bool setPending_ = false;
    bool setOn_ = false;
    uint32_t setToken_ = 0;
    bool inflightOn_ = false;
    uint32_t inflightToken_ = 0;

    bool refreshNow_ = true;
    uint32_t lastPollMs_ = 0;
    uint32_t retryAtMs_ = 0;
    bool online_ = false;
    uint8_t failures_ = 0;
    char lastError_[40] = {};
};

}  // namespace shelly
}  // namespace hd
