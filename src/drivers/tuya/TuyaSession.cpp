#include "drivers/tuya/TuyaSession.h"

#include <cstdio>
#include <cstring>

#include "core/Log.h"

namespace hd {
namespace tuya {

const char* toString(TuyaSession::State s) {
    switch (s) {
        case TuyaSession::State::Disabled: return "disabled";
        case TuyaSession::State::Idle: return "idle";
        case TuyaSession::State::Connecting: return "connecting";
        case TuyaSession::State::Negotiating: return "negotiating";
        case TuyaSession::State::Ready: return "ready";
        case TuyaSession::State::Backoff: return "backoff";
    }
    return "?";
}

const char* toString(TuyaSession::Result r) {
    switch (r) {
        case TuyaSession::Result::Ok: return "ok";
        case TuyaSession::Result::Timeout: return "timeout";
        case TuyaSession::Result::Offline: return "offline";
        case TuyaSession::Result::AuthError: return "auth-error";
        case TuyaSession::Result::Rejected: return "rejected";
        case TuyaSession::Result::Unsupported: return "unsupported";
    }
    return "?";
}

void TuyaSession::configure(const char* devId, const char* host, uint16_t port, Version v, const uint8_t key[16]) {
    disable();
    devId_ = devId ? devId : "";
    snprintf(host_, sizeof(host_), "%s", host ? host : "");
    port_ = port ? port : 6668;
    codec_.configure(v, key);
    failures_ = 0;
    authFailed_ = false;
    setError(versionSupported(v) ? "" : "Unsupported protocol version");
}

void TuyaSession::setHost(const char* host) {
    if (!host || !strcmp(host, host_)) return;
    snprintf(host_, sizeof(host_), "%s", host);
    HD_LOG("TUYA", "%s address changed to %s", devId_.c_str(), host_);
    if (state_ != State::Disabled) {
        sock_.close();
        completeInflight(Result::Offline, 0);
        failures_ = 0;
        nextAttempt_ = 0;
        setState(State::Idle);
    }
}

void TuyaSession::enable() {
    if (state_ != State::Disabled) return;
    if (!versionSupported(codec_.version())) return;
    nextAttempt_ = 0;
    setState(State::Idle);
}

void TuyaSession::disable() {
    sock_.close();
    completeInflight(Result::Offline, 0);
    expireQueue(UINT32_MAX, Result::Offline);
    queueCount_ = 0;
    txPending_.clear();
    if (state_ != State::Disabled) setState(State::Disabled);
}

void TuyaSession::setState(State s) {
    if (state_ == s) return;
    state_ = s;
    stateSince_ = nowMs_;
    if (listener_) listener_->onSessionState(*this, s);
}

void TuyaSession::setError(const char* e) { snprintf(lastError_, sizeof(lastError_), "%s", e ? e : ""); }

uint32_t TuyaSession::unixTime() const { return clock_ ? clock_() : 0; }

void TuyaSession::startConnect(uint32_t now) {
    if (!host_[0]) {
        setError("No IP address yet");
        nextAttempt_ = now + 5000;
        setState(State::Backoff);
        if (listener_) listener_->onUnreachable(*this);
        return;
    }
    reader_.reset();
    txPending_.clear();
    codec_.clearSessionKey();
    HD_LOGD("TUYA", "%s connecting to %s:%u (v%s)", devId_.c_str(), host_, port_, versionString(codec_.version()));
    if (!sock_.open(host_, port_)) {
        fail(now, "Connection failed");
        return;
    }
    setState(State::Connecting);
}

void TuyaSession::fail(uint32_t now, const char* why, bool authProblem) {
    sock_.close();
    txPending_.clear();
    completeInflight(authProblem ? Result::AuthError : Result::Offline, now);
    ++failures_;
    authFailed_ = authProblem;
    setError(why);
    uint32_t backoff = authProblem ? 30000 : 1000u << (failures_ < 6 ? failures_ - 1 : 5);
    if (backoff > 30000) backoff = 30000;
    nextAttempt_ = now + backoff;
    HD_LOG("TUYA", "%s %s (attempt %u, retry in %us)", devId_.c_str(), why, unsigned(failures_), unsigned(backoff / 1000));
    setState(State::Backoff);
    if (listener_ && (failures_ == 3 || failures_ % 6 == 0)) listener_->onUnreachable(*this);
}

void TuyaSession::drop(uint32_t now, const char* why) {
    sock_.close();
    txPending_.clear();
    completeInflight(Result::Offline, now);
    ++failures_;
    setError(why);
    uint32_t backoff = 500u << (failures_ < 7 ? failures_ - 1 : 6);  // 0.5 s .. 32 s
    nextAttempt_ = now + (backoff > 30000 ? 30000 : backoff);
    HD_LOG("TUYA", "%s link lost: %s", devId_.c_str(), why);
    setState(State::Backoff);
}

bool TuyaSession::queueQuery(uint32_t token) {
    for (size_t i = 0; i < queueCount_; ++i) {
        Request& r = queue_[i];
        if (r.kind == Kind::Query) {
            if (token && r.tokenCount < 6) r.tokens[r.tokenCount++] = token;
            return true;
        }
    }
    if (queueCount_ >= kQueueLen) return false;
    Request& r = queue_[queueCount_++];
    r = Request();
    r.kind = Kind::Query;
    r.queuedAt = nowMs_;
    if (token) r.tokens[r.tokenCount++] = token;
    return true;
}

bool TuyaSession::queueControl(const Dps& dps, uint32_t token) {
    if (state_ == State::Disabled) return false;
    if (state_ == State::Backoff && !authFailed_) nextAttempt_ = nowMs_;  // user intent: retry now
    // Merge with a queued (not yet sent) control write.
    for (size_t i = 0; i < queueCount_; ++i) {
        Request& r = queue_[i];
        if (r.kind == Kind::Control && r.tokenCount < 6) {
            r.dps.merge(dps);
            if (token) r.tokens[r.tokenCount++] = token;
            r.queuedAt = nowMs_;
            return true;
        }
    }
    if (queueCount_ >= kQueueLen) return false;
    Request& r = queue_[queueCount_++];
    r = Request();
    r.kind = Kind::Control;
    r.dps = dps;
    r.queuedAt = nowMs_;
    if (token) r.tokens[r.tokenCount++] = token;
    return true;
}

void TuyaSession::expireQueue(uint32_t now, Result result) {
    size_t w = 0;
    for (size_t i = 0; i < queueCount_; ++i) {
        Request& r = queue_[i];
        if (now == UINT32_MAX || now - r.queuedAt > kQueueMaxAge) {
            for (uint8_t k = 0; k < r.tokenCount; ++k) {
                if (listener_) listener_->onRequestDone(*this, r.tokens[k], result, 0);
            }
        } else {
            if (w != i) queue_[w] = queue_[i];
            ++w;
        }
    }
    queueCount_ = w;
}

void TuyaSession::completeInflight(Result r, uint32_t now) {
    if (inflight_.kind == Kind::None) return;
    Request done = inflight_;
    inflight_ = Request();
    uint32_t rtt = now >= inflightSentAt_ ? now - inflightSentAt_ : 0;
    if (r == Result::Ok) timeouts_ = 0;
    for (uint8_t k = 0; k < done.tokenCount; ++k) {
        if (listener_) listener_->onRequestDone(*this, done.tokens[k], r, rtt);
    }
}

bool TuyaSession::sendFrame(uint32_t command, const uint8_t* data, size_t len) {
    Bytes frame;
    if (!codec_.encode(command, seq_++, data, len, frame)) {
        setError("Encode failed");
        return false;
    }
    txPending_.insert(txPending_.end(), frame.begin(), frame.end());
    lastTxMs_ = nowMs_;
    return flushTx();
}

bool TuyaSession::sendFrame(uint32_t command, const std::string& payload) {
    return sendFrame(command, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
}

bool TuyaSession::flushTx() {
    while (!txPending_.empty()) {
        int n = sock_.send(txPending_.data(), txPending_.size());
        if (n < 0) return false;
        if (n == 0) return true;  // socket buffer full; retry next loop
        txPending_.erase(txPending_.begin(), txPending_.begin() + n);
    }
    return true;
}

void TuyaSession::sendNext(uint32_t now) {
    while (queueCount_ > 0 && inflight_.kind == Kind::None) {
        Request r = queue_[0];
        for (size_t i = 1; i < queueCount_; ++i) queue_[i - 1] = queue_[i];
        --queueCount_;
        if (now - r.queuedAt > kQueueMaxAge) {
            for (uint8_t k = 0; k < r.tokenCount; ++k) {
                if (listener_) listener_->onRequestDone(*this, r.tokens[k], Result::Timeout, 0);
            }
            continue;
        }
        const Version v = codec_.version();
        const uint32_t t = unixTime();
        bool ok;
        if (r.kind == Kind::Query) {
            ok = sendFrame(queryCommand(v), buildQueryJson(v, devId_, t));
            lastQueryMs_ = now;
        } else {
            ok = sendFrame(controlCommand(v), buildControlJson(v, devId_, t, r.dps));
            HD_LOGD("TUYA", "%s control %s", devId_.c_str(), dpsToJson(r.dps).c_str());
        }
        inflight_ = r;
        inflightSentAt_ = now;
        if (!ok) {
            drop(now, "Send failed");
            return;
        }
    }
}

void TuyaSession::onReady(uint32_t now) {
    // failures_ is cleared only once the device actually answers (handleFrame):
    // some bulbs accept TCP and then close it while an old session lingers.
    timeouts_ = 0;
    authFailed_ = false;
    lastRxMs_ = now;
    setError("");
    setState(State::Ready);
    HD_LOG("TUYA", "%s connected (%s, v%s)", devId_.c_str(), host_, versionString(codec_.version()));
    queueQuery(0);  // full status after every (re)connect
}

void TuyaSession::loop(uint32_t now) {
    nowMs_ = now;
    switch (state_) {
        case State::Disabled:
            return;
        case State::Idle:
        case State::Backoff:
            expireQueue(now, Result::Offline);
            if (int32_t(now - nextAttempt_) >= 0) startConnect(now);
            return;
        case State::Connecting: {
            expireQueue(now, Result::Offline);
            SocketConnection::State s = sock_.poll();
            if (s == SocketConnection::State::Connected) {
                lastRxMs_ = now;
                if (codec_.version() == Version::V34) {
                    crypto::randomBytes(localNonce_, sizeof(localNonce_));
                    setState(State::Negotiating);
                    if (!sendFrame(cmd::SESS_KEY_NEG_START, localNonce_, sizeof(localNonce_))) {
                        fail(now, "Key exchange send failed");
                    }
                } else {
                    onReady(now);
                }
            } else if (s == SocketConnection::State::Failed || now - stateSince_ > kConnectTimeout) {
                fail(now, s == SocketConnection::State::Failed ? "Connection refused" : "Connection timed out");
            }
            return;
        }
        case State::Negotiating:
            expireQueue(now, Result::Offline);
            pump(now);
            if (state_ == State::Negotiating && now - stateSince_ > kResponseTimeout) {
                fail(now, "No key exchange reply");
            }
            return;
        case State::Ready:
            break;
    }

    pump(now);
    if (state_ != State::Ready) return;

    if (inflight_.kind != Kind::None && now - inflightSentAt_ > kResponseTimeout) {
        HD_LOG("TUYA", "%s request timed out", devId_.c_str());
        completeInflight(Result::Timeout, now);
        if (++timeouts_ >= 2) {
            drop(now, "Device stopped responding");
            return;
        }
    }
    if (inflight_.kind == Kind::None) {
        if (queueCount_ > 0) {
            sendNext(now);
        } else if (refreshAt_ && int32_t(now - refreshAt_) >= 0) {
            refreshAt_ = 0;
            queueQuery(0);
        } else if (now - lastQueryMs_ > kRefreshInterval) {
            queueQuery(0);
        } else if (now - lastTxMs_ > kHeartbeatInterval) {
            if (!sendFrame(cmd::HEART_BEAT, nullptr, 0)) drop(now, "Heartbeat send failed");
        }
    }
    if (state_ == State::Ready && now - lastRxMs_ > kDeadLinkTimeout) drop(now, "No heartbeat reply");
}

void TuyaSession::pump(uint32_t now) {
    if (!flushTx()) {
        state_ == State::Negotiating ? fail(now, "Write failed") : drop(now, "Write failed");
        return;
    }
    uint8_t buf[512];
    for (int guard = 0; guard < 8; ++guard) {
        int n = sock_.recv(buf, sizeof(buf));
        if (n == 0) break;
        if (n < 0) {
            if (state_ == State::Negotiating) {
                // Devices close the socket when the key exchange fails.
                fail(now, "Closed during key exchange (check key)", true);
            } else {
                drop(now, "Connection closed by device");
            }
            return;
        }
        reader_.feed(buf, size_t(n));
    }
    Message m;
    for (int guard = 0; guard < 16; ++guard) {
        FrameReader::Result r = reader_.next(codec_, m);
        if (r == FrameReader::Result::NeedMore) break;
        if (r == FrameReader::Result::Corrupt) {
            HD_LOG("TUYA", "%s discarded corrupt frame", devId_.c_str());
            if (state_ == State::Negotiating) {
                fail(now, "Key exchange rejected (check key)", true);
                return;
            }
            continue;
        }
        handleFrame(m, now);
        if (state_ != State::Ready && state_ != State::Negotiating) return;
    }
}

void TuyaSession::handleFrame(const Message& m, uint32_t now) {
    lastRxMs_ = now;
    if (state_ == State::Ready) failures_ = 0;  // device is really talking to us
    switch (m.cmd) {
        case cmd::SESS_KEY_NEG_RES: {
            if (state_ != State::Negotiating) return;
            Bytes plain;
            uint8_t mac[32];
            if (!codec_.decodePayloadBytes(m, plain) || plain.size() < 48 ||
                !crypto::hmacSha256(codec_.localKey(), 16, localNonce_, 16, mac) || memcmp(mac, plain.data() + 16, 32) != 0) {
                fail(now, "Key exchange rejected (check key)", true);
                return;
            }
            uint8_t remote[16];
            memcpy(remote, plain.data(), 16);
            if (!crypto::hmacSha256(codec_.localKey(), 16, remote, 16, mac) ||
                !sendFrame(cmd::SESS_KEY_NEG_FINISH, mac, sizeof(mac))) {
                fail(now, "Key exchange send failed");
                return;
            }
            uint8_t x[16];
            for (int i = 0; i < 16; ++i) x[i] = localNonce_[i] ^ remote[i];
            Bytes sk;
            if (!crypto::aesEcbEncrypt(codec_.localKey(), x, 16, sk, false)) {
                fail(now, "Session key derivation failed");
                return;
            }
            codec_.setSessionKey(sk.data());
            onReady(now);
            return;
        }
        case cmd::HEART_BEAT:
            return;
        case cmd::STATUS:
        case cmd::DP_QUERY:
        case cmd::DP_QUERY_NEW:
        case cmd::CONTROL:
        case cmd::CONTROL_NEW:
            break;
        default:
            HD_LOGD("TUYA", "%s ignoring cmd 0x%02x", devId_.c_str(), unsigned(m.cmd));
            return;
    }

    const bool isControl = m.cmd == cmd::CONTROL || m.cmd == cmd::CONTROL_NEW;
    const bool isQuery = m.cmd == cmd::DP_QUERY || m.cmd == cmd::DP_QUERY_NEW;

    if (m.hasRetcode && m.retcode != 0) {
        HD_LOG("TUYA", "%s cmd 0x%02x returned error %u", devId_.c_str(), unsigned(m.cmd), unsigned(m.retcode));
        setError("Device rejected request");
        if ((isControl && inflight_.kind == Kind::Control) || (isQuery && inflight_.kind == Kind::Query)) {
            completeInflight(Result::Rejected, now);
        }
        return;
    }

    std::string json;
    Dps dps;
    bool hasDps = false;
    if (!m.payload.empty()) {
        if (!codec_.decodePayload(m, json)) {
            HD_LOG("TUYA", "%s payload could not be decrypted (check local key)", devId_.c_str());
            setError("Cannot decrypt (check key)");
            if (inflight_.kind != Kind::None) completeInflight(Result::AuthError, now);
            return;
        }
        hasDps = parseDpsJson(json, dps);
    }

    if (hasDps && listener_) listener_->onDps(*this, dps, isQuery);

    if (isQuery) {
        if (inflight_.kind == Kind::Query) completeInflight(hasDps ? Result::Ok : Result::Rejected, now);
    } else if (m.cmd == cmd::STATUS) {
        refreshAt_ = 0;  // device pushed its new state; no follow-up query needed
        if (inflight_.kind == Kind::Control) completeInflight(Result::Ok, now);
    } else if (isControl) {
        if (inflight_.kind == Kind::Control) {
            completeInflight(Result::Ok, now);
            if (!hasDps) refreshAt_ = now + kPostControlRefresh;
        }
    }
}

}  // namespace tuya
}  // namespace hd
