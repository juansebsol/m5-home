#include "drivers/shelly/ShellySession.h"

#include <cstring>

#ifdef ARDUINO
#include <Arduino.h>
#else
#include <chrono>
#include <thread>
#endif

#include "core/Log.h"

namespace hd {
namespace shelly {

namespace {
constexpr size_t kMaxResponse = 8 * 1024;  // Gen1 /status is the largest (~2 KB)

#ifdef ARDUINO
uint32_t hd_millis() { return millis(); }
void hd_sleep_ms(uint32_t ms) { delay(ms); }
#else
uint32_t hd_millis() {
    using namespace std::chrono;
    return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
void hd_sleep_ms(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#endif
}

bool fetchBlocking(const char* ip, const std::string& path, int& httpStatus, std::string& body, uint32_t timeoutMs) {
    httpStatus = 0;
    body.clear();
    SocketConnection sock;
    if (!sock.open(ip, 80)) return false;
    const std::string req = buildGet(ip, path);
    size_t off = 0;
    std::string rx;
    const uint32_t start = hd_millis();
    for (;;) {
        if (hd_millis() - start > timeoutMs) return false;
        const SocketConnection::State st = sock.poll();
        if (st == SocketConnection::State::Failed) return false;
        if (st != SocketConnection::State::Connected) {
            hd_sleep_ms(2);
            continue;
        }
        if (off < req.size()) {
            const int n = sock.send(reinterpret_cast<const uint8_t*>(req.data()) + off, req.size() - off);
            if (n < 0) return false;
            off += size_t(n);
            continue;
        }
        uint8_t buf[512];
        const int n = sock.recv(buf, sizeof(buf));
        if (n == 0) {
            hd_sleep_ms(2);
            continue;
        }
        if (n < 0) break;  // closed: reply complete
        if (rx.size() + size_t(n) > kMaxResponse) return false;
        rx.append(reinterpret_cast<const char*>(buf), size_t(n));
    }
    HttpResponse resp;
    if (!parseHttpResponse(rx.data(), rx.size(), resp)) return false;
    httpStatus = resp.status;
    body.assign(resp.body, resp.bodyLen);
    return true;
}

void ShellySession::configure(const char* host, uint8_t gen, uint8_t channel) {
    disable();
    copyStr(host_, host ? host : "");
    gen_ = gen ? gen : 2;
    channel_ = channel;
    failures_ = 0;
    online_ = false;
    lastError_[0] = '\0';
}

void ShellySession::setHost(const char* host) {
    if (!host || !strcmp(host, host_)) return;
    copyStr(host_, host);
    retryAtMs_ = 0;
    refreshNow_ = true;
}

void ShellySession::enable() {
    if (enabled_) return;
    enabled_ = true;
    refreshNow_ = true;
    retryAtMs_ = 0;
}

void ShellySession::disable() {
    enabled_ = false;
    sock_.close();
    phase_ = Phase::Idle;
    if (kind_ == Kind::Set && listener_) listener_->onShellyDone(*this, inflightToken_, false, 0);
    if (setPending_ && listener_) listener_->onShellyDone(*this, setToken_, false, 0);
    kind_ = Kind::None;
    setPending_ = false;
    if (online_) {
        online_ = false;
        if (listener_) listener_->onShellyLink(*this);
    }
}

bool ShellySession::queueSet(bool on, uint32_t token) {
    if (!enabled_ || !host_[0]) return false;
    if (setPending_ && listener_) listener_->onShellyDone(*this, setToken_, true, 0);  // superseded
    setPending_ = true;
    setOn_ = on;
    setToken_ = token;
    return true;
}

void ShellySession::start(Kind k, uint32_t nowMs) {
    kind_ = k;
    startedMs_ = nowMs;
    rx_.clear();
    txOff_ = 0;
    if (k == Kind::Set) {
        inflightOn_ = setOn_;
        inflightToken_ = setToken_;
        setPending_ = false;
        tx_ = buildGet(host_, setPath(gen_, channel_, inflightOn_));
    } else {
        refreshNow_ = false;
        lastPollMs_ = nowMs;
        tx_ = buildGet(host_, statusPath(gen_, channel_));
    }
    if (!sock_.open(host_, 80)) {
        finish(false, nowMs, "Can't open connection");
        return;
    }
    phase_ = Phase::Connecting;
}

void ShellySession::finish(bool ok, uint32_t nowMs, const char* error) {
    sock_.close();
    phase_ = Phase::Idle;
    const Kind k = kind_;
    kind_ = Kind::None;
    const bool wasOnline = online_;
    const uint8_t wasFailures = failures_;
    if (ok) {
        failures_ = 0;
        online_ = true;
        lastError_[0] = '\0';
    } else {
        if (failures_ < 255) ++failures_;
        if (failures_ >= 2) online_ = false;
        copyStr(lastError_, error ? error : "No response");
        const uint32_t shift = failures_ > 5 ? 5 : failures_ - 1;
        uint32_t backoff = 1000u << shift;
        if (backoff > 30000) backoff = 30000;
        retryAtMs_ = nowMs + backoff;
    }
    if (k == Kind::Set) {
        if (listener_) listener_->onShellyDone(*this, inflightToken_, ok, nowMs - startedMs_);
        if (ok) refreshNow_ = true;  // confirm the real output state right away
    }
    if (listener_ && (wasOnline != online_ || wasFailures != failures_)) listener_->onShellyLink(*this);
}

void ShellySession::handleResponse(uint32_t nowMs) {
    HttpResponse resp;
    if (!parseHttpResponse(rx_.data(), rx_.size(), resp)) {
        finish(false, nowMs, "Bad reply from device");
        return;
    }
    if (resp.status == 401) {
        finish(false, nowMs, "Device needs a password");
        return;
    }
    if (resp.status != 200) {
        finish(false, nowMs, "Device returned an error");
        return;
    }
    if (kind_ == Kind::Set) {
        finish(parseSetReply(resp.body, resp.bodyLen, gen_), nowMs, "Device rejected the command");
        return;
    }
    Status st;
    if (!parseStatus(resp.body, resp.bodyLen, gen_, channel_, st)) {
        finish(false, nowMs, "Unexpected status reply");
        return;
    }
    finish(true, nowMs, nullptr);
    if (listener_) listener_->onShellyStatus(*this, st);
}

void ShellySession::loop(uint32_t nowMs) {
    if (!enabled_ || !host_[0]) return;

    if (phase_ == Phase::Idle) {
        if (setPending_) {
            start(Kind::Set, nowMs);  // user commands are always tried right away
        } else if (int32_t(nowMs - retryAtMs_) >= 0 && (refreshNow_ || nowMs - lastPollMs_ >= kPollMs)) {
            start(Kind::Status, nowMs);
        }
        if (phase_ == Phase::Idle) return;
    }

    if (nowMs - startedMs_ > kRequestTimeoutMs) {
        finish(false, nowMs, "Device did not respond");
        return;
    }
    if (phase_ == Phase::Connecting) {
        const SocketConnection::State s = sock_.poll();
        if (s == SocketConnection::State::Failed) {
            finish(false, nowMs, "Can't reach device");
            return;
        }
        if (s != SocketConnection::State::Connected) return;
        phase_ = Phase::Sending;
    }
    if (phase_ == Phase::Sending) {
        const int n = sock_.send(reinterpret_cast<const uint8_t*>(tx_.data()) + txOff_, tx_.size() - txOff_);
        if (n < 0) {
            finish(false, nowMs, "Connection lost");
            return;
        }
        txOff_ += size_t(n);
        if (txOff_ < tx_.size()) return;
        phase_ = Phase::Receiving;
    }
    if (phase_ == Phase::Receiving) {
        uint8_t buf[512];
        for (int i = 0; i < 8; ++i) {
            const int n = sock_.recv(buf, sizeof(buf));
            if (n == 0) return;  // nothing yet
            if (n < 0) {         // closed: HTTP/1.0 reply is complete
                if (rx_.empty()) {
                    finish(false, nowMs, "Connection closed");
                } else {
                    handleResponse(nowMs);
                }
                return;
            }
            if (rx_.size() + size_t(n) > kMaxResponse) {
                finish(false, nowMs, "Reply too large");
                return;
            }
            rx_.append(reinterpret_cast<const char*>(buf), size_t(n));
        }
    }
}

}  // namespace shelly
}  // namespace hd
