#include "network/SocketConnection.h"

#include <cerrno>
#include <cstring>

#if defined(ESP_PLATFORM)
#include <lwip/inet.h>
#include <lwip/sockets.h>
#define HD_CLOSESOCKET(fd) lwip_close(fd)
#define HD_SEND_FLAGS 0
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define HD_CLOSESOCKET(fd) ::close(fd)
#ifdef MSG_NOSIGNAL
#define HD_SEND_FLAGS MSG_NOSIGNAL
#else
#define HD_SEND_FLAGS 0
#endif
#endif

namespace hd {

bool SocketConnection::open(const char* ipv4, uint16_t port) {
    close();
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ipv4, &addr.sin_addr) != 1) {
        lastErr_ = EINVAL;
        state_ = State::Failed;
        return false;
    }
    fd_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd_ < 0) {
        lastErr_ = errno;
        state_ = State::Failed;
        return false;
    }
    int flags = fcntl(fd_, F_GETFL, 0);
    fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
    int one = 1;
    setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#if !defined(ESP_PLATFORM) && defined(SO_NOSIGPIPE)
    setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

    int rc = connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc == 0) {
        state_ = State::Connected;
        return true;
    }
    if (errno == EINPROGRESS || errno == EWOULDBLOCK) {
        state_ = State::Connecting;
        return true;
    }
    lastErr_ = errno;
    close();
    state_ = State::Failed;
    return false;
}

SocketConnection::State SocketConnection::poll() {
    if (state_ != State::Connecting) return state_;
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd_, &wfds);
    timeval tv{0, 0};
    int rc = select(fd_ + 1, nullptr, &wfds, nullptr, &tv);
    if (rc < 0) {
        lastErr_ = errno;
        close();
        state_ = State::Failed;
    } else if (rc > 0 && FD_ISSET(fd_, &wfds)) {
        int err = 0;
        socklen_t len = sizeof(err);
        getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &len);
        if (err == 0) {
            state_ = State::Connected;
        } else {
            lastErr_ = err;
            close();
            state_ = State::Failed;
        }
    }
    return state_;
}

int SocketConnection::send(const uint8_t* data, size_t len) {
    if (state_ != State::Connected) return -1;
    ssize_t n = ::send(fd_, data, len, HD_SEND_FLAGS);
    if (n >= 0) return int(n);
    if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
    lastErr_ = errno;
    close();
    state_ = State::Failed;
    return -1;
}

int SocketConnection::recv(uint8_t* buf, size_t len) {
    if (state_ != State::Connected) return -1;
    ssize_t n = ::recv(fd_, buf, len, 0);
    if (n > 0) return int(n);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    lastErr_ = n == 0 ? ECONNRESET : errno;
    close();
    state_ = State::Failed;
    return -1;
}

void SocketConnection::close() {
    if (fd_ >= 0) {
        HD_CLOSESOCKET(fd_);
        fd_ = -1;
    }
    state_ = State::Closed;
}

}  // namespace hd
