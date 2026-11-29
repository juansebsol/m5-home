// Home Deck — decoder for Tuya LAN discovery beacons.
//
// Devices broadcast a beacon every few seconds:
//   UDP 6666  protocol <=3.1  plaintext JSON in a 55AA frame
//   UDP 6667  protocol 3.3/3.4  AES-128-ECB with the public "UDP key"
//   UDP 7000  protocol 3.5  AES-128-GCM (6699 frame) with the same key
// The UDP key is md5("yGAdlopoPVldABfn") — a published constant, not a secret.
#pragma once

#include <cstddef>
#include <cstdint>

namespace hd {
namespace tuya {

struct BeaconInfo {
    char gwId[32] = {};
    char ip[16] = {};
    char version[6] = {};
    char productKey[24] = {};
};

bool decodeBeacon(const uint8_t* data, size_t len, BeaconInfo& out);

}  // namespace tuya
}  // namespace hd
