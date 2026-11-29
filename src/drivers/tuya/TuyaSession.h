// Home Deck — one Tuya LAN connection: connect, (3.4) key negotiation,
// request queue, heartbeats, unsolicited status, bounded reconnection.
//
// Driven by loop() from the network task; never blocks. Requests are strictly
// serialised per device (one in flight), and queued control writes to the
// same device are merged so slider drags cannot flood the device.
#pragma once

#include <cstdint>
#include <string>

#include "drivers/tuya/TuyaProtocol.h"
#include "network/SocketConnection.h"

namespace hd {
namespace tuya {

class TuyaSession {
public:
    enum class State : uint8_t { Disabled, Idle, Connecting, Negotiating, Ready, Backoff };
    enum class Result : uint8_t { Ok, Timeout, Offline, AuthError, Rejected, Unsupported };

    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onSessionState(TuyaSession& s, State st) = 0;
        // `full` is true for complete status (query response).
        virtual void onDps(TuyaSession& s, const Dps& dps, bool full) = 0;
        virtual void onRequestDone(TuyaSession& s, uint32_t token, Result r, uint32_t rttMs) = 0;
        // Called after repeated connection failures — a hint to rediscover the IP.
        virtual void onUnreachable(TuyaSession& s) = 0;
    };

    using Clock = uint32_t (*)();   // unix seconds for the "t" field

    TuyaSession() = default;
    void configure(const char* devId, const char* host, uint16_t port, Version v, const uint8_t key[16]);
    void setHost(const char* host);  // reconnects if changed
    void setListener(Listener* l) { listener_ = l; }
    void setClock(Clock c) { clock_ = c; }
    void setUserData(int v) { userData_ = v; }
    int userData() const { return userData_; }

    void enable();
    void disable();
    void loop(uint32_t nowMs);

    bool queueQuery(uint32_t token);
    bool queueControl(const Dps& dps, uint32_t token);

    State state() const { return state_; }
    const char* host() const { return host_; }
    const std::string& deviceId() const { return devId_; }
    Version version() const { return codec_.version(); }
    uint32_t consecutiveFailures() const { return failures_; }
    bool authFailed() const { return authFailed_; }
    const char* lastError() const { return lastError_; }
    uint32_t lastRxMs() const { return lastRxMs_; }

    // Tunables (ms).
    static constexpr uint32_t kConnectTimeout = 3000;
    static constexpr uint32_t kResponseTimeout = 3000;
    static constexpr uint32_t kHeartbeatInterval = 10000;
    static constexpr uint32_t kDeadLinkTimeout = 25000;
    static constexpr uint32_t kQueueMaxAge = 4000;  // never execute stale commands
    static constexpr uint32_t kRefreshInterval = 60000;
    static constexpr uint32_t kPostControlRefresh = 1200;

private:
    enum class Kind : uint8_t { None, Query, Control };
    struct Request {
        Kind kind = Kind::None;
        Dps dps;
        uint32_t tokens[6] = {};
        uint8_t tokenCount = 0;
        uint32_t queuedAt = 0;
    };
    static constexpr size_t kQueueLen = 4;

    void setState(State s);
    void startConnect(uint32_t now);
    void fail(uint32_t now, const char* why, bool authProblem = false);
    void drop(uint32_t now, const char* why);
    void onReady(uint32_t now);
    void pump(uint32_t now);
    void handleFrame(const Message& m, uint32_t now);
    bool sendFrame(uint32_t command, const std::string& payload);
    bool sendFrame(uint32_t command, const uint8_t* data, size_t len);
    bool flushTx();
    void sendNext(uint32_t now);
    void completeInflight(Result r, uint32_t now);
    void expireQueue(uint32_t now, Result r);
    void setError(const char* e);
    uint32_t unixTime() const;

    Listener* listener_ = nullptr;
    Clock clock_ = nullptr;
    int userData_ = -1;

    std::string devId_;
    char host_[40] = {};
    uint16_t port_ = 6668;
    Codec codec_;
    FrameReader reader_;
    SocketConnection sock_;

    State state_ = State::Disabled;
    bool authFailed_ = false;
    uint32_t nowMs_ = 0;
    Bytes txPending_;
    uint32_t seq_ = 1;
    uint32_t stateSince_ = 0;
    uint32_t nextAttempt_ = 0;
    uint32_t failures_ = 0;
    uint32_t lastRxMs_ = 0;
    uint32_t lastTxMs_ = 0;
    uint32_t lastQueryMs_ = 0;
    uint32_t refreshAt_ = 0;
    uint8_t localNonce_[16] = {};
    uint8_t timeouts_ = 0;

    Request queue_[kQueueLen];
    size_t queueCount_ = 0;
    Request inflight_;
    uint32_t inflightSentAt_ = 0;
    char lastError_[40] = {};
};

const char* toString(TuyaSession::State s);
const char* toString(TuyaSession::Result r);

}  // namespace tuya
}  // namespace hd
