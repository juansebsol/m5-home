// Home Deck — non-blocking TCP client socket (BSD sockets: lwIP on ESP32).
//
// One network task multiplexes every device connection, so nothing here may
// block: connect() returns immediately and completion is detected by poll().
#pragma once

#include <cstddef>
#include <cstdint>

namespace hd {

class SocketConnection {
public:
    enum class State : uint8_t { Closed, Connecting, Connected, Failed };

    SocketConnection() = default;
    ~SocketConnection() { close(); }
    SocketConnection(const SocketConnection&) = delete;
    SocketConnection& operator=(const SocketConnection&) = delete;

    // Starts a connection to an IPv4 literal. Returns false on immediate failure.
    bool open(const char* ipv4, uint16_t port);
    // Advances a pending connect. Cheap to call every loop.
    State poll();
    // Returns bytes written (possibly fewer than len), 0 if the socket buffer
    // is full, or -1 on error.
    int send(const uint8_t* data, size_t len);
    // Returns bytes read, 0 if nothing is available, -1 if closed or failed.
    int recv(uint8_t* buf, size_t len);
    void close();

    State state() const { return state_; }
    int lastError() const { return lastErr_; }

private:
    int fd_ = -1;
    State state_ = State::Closed;
    int lastErr_ = 0;
};

}  // namespace hd
