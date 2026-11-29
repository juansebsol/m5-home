#include "drivers/tuya/TuyaDiscovery.h"

#include <lwip/sockets.h>

#include <cerrno>
#include <cstring>

#include "core/Log.h"

namespace hd {
namespace tuya {

namespace {
const uint16_t kPorts[3] = {6666, 6667, 7000};
}

bool TuyaDiscovery::start(Callback cb, void* ctx) {
    stop();
    cb_ = cb;
    ctx_ = ctx;
    int opened = 0;
    for (int i = 0; i < 3; ++i) {
        int fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) continue;
        int one = 1;
        lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        lwip_setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(kPorts[i]);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (lwip_bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            HD_LOG("DISCOVERY", "bind udp/%u failed (%d)", kPorts[i], errno);
            lwip_close(fd);
            continue;
        }
        lwip_fcntl(fd, F_SETFL, lwip_fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        fds_[i] = fd;
        ++opened;
    }
    HD_LOG("DISCOVERY", "Listening on %d/3 beacon ports", opened);
    return opened > 0;
}

void TuyaDiscovery::stop() {
    for (int& fd : fds_) {
        if (fd >= 0) lwip_close(fd);
        fd = -1;
    }
}

void TuyaDiscovery::poll(uint32_t nowMs) {
    uint8_t buf[512];
    for (int i = 0; i < 3; ++i) {
        if (fds_[i] < 0) continue;
        for (int guard = 0; guard < 8; ++guard) {
            int n = lwip_recvfrom(fds_[i], buf, sizeof(buf), 0, nullptr, nullptr);
            if (n <= 0) break;
            BeaconInfo info;
            if (!decodeBeacon(buf, size_t(n), info)) continue;
            ++beacons_;
            size_t k = 0;
            while (k < seenCount_ && strcmp(seen_[k].info.gwId, info.gwId) != 0) ++k;
            if (k == seenCount_) {
                if (seenCount_ < kMaxSeen) {
                    ++seenCount_;
                } else {
                    // Replace the stalest entry.
                    k = 0;
                    for (size_t j = 1; j < kMaxSeen; ++j) {
                        if (seen_[j].lastSeenMs < seen_[k].lastSeenMs) k = j;
                    }
                }
                HD_LOGD("DISCOVERY", "Found %s at %s (v%s)", info.gwId, info.ip, info.version);
            }
            seen_[k].info = info;
            seen_[k].lastSeenMs = nowMs;
            if (cb_) cb_(info, ctx_);
        }
    }
}

}  // namespace tuya
}  // namespace hd
