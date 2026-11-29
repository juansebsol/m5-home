// Home Deck — USB serial provisioning.
//
// Line-oriented JSON protocol at 115200 baud. Requests are single-line JSON
// objects with a "cmd" field; every reply is one line starting with "@HD ".
// Secrets (local keys, Wi-Fi passwords) are accepted but never echoed or
// logged. See docs/provisioning.md and tools/provisioning/homedeck.py.
#pragma once

#include <cstddef>

#include "app/AppMessages.h"

namespace hd {

class SerialProvisioning {
public:
    void begin();
    void poll();
    void onEvent(const AppEvent& e);

private:
    void handleLine(char* line);
    char line_[3072] = {};
    size_t len_ = 0;
    bool overflow_ = false;
    bool streamStates_ = false;
};

SerialProvisioning& provisioning();

}  // namespace hd
