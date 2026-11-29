// Home Deck — passive Tuya discovery listener (UDP 6666 / 6667 / 7000).
//
// Only listens for broadcasts devices send anyway; never scans the network.
#pragma once

#include <cstdint>

#include "drivers/tuya/TuyaDiscoveryCodec.h"

namespace hd {
namespace tuya {

class TuyaDiscovery {
public:
    using Callback = void (*)(const BeaconInfo& info, void* ctx);
    static constexpr size_t kMaxSeen = 24;
    struct Seen {
        BeaconInfo info;
        uint32_t lastSeenMs = 0;
    };

    bool start(Callback cb, void* ctx);
    void stop();
    void poll(uint32_t nowMs);
    bool running() const { return fds_[0] >= 0 || fds_[1] >= 0 || fds_[2] >= 0; }

    size_t seenCount() const { return seenCount_; }
    const Seen& seen(size_t i) const { return seen_[i]; }
    uint32_t beaconCount() const { return beacons_; }

private:
    int fds_[3] = {-1, -1, -1};
    Callback cb_ = nullptr;
    void* ctx_ = nullptr;
    Seen seen_[kMaxSeen];
    size_t seenCount_ = 0;
    uint32_t beacons_ = 0;
};

}  // namespace tuya
}  // namespace hd
