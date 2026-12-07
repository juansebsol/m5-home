#include "voice/VoiceActivity.h"

namespace hd {
namespace voice {

void VoiceActivity::reset() {
    frame_ = 0;
    inBurst_ = false;
    start_ = lastLoud_ = 0;
    length_ = 0;
    noise_ = cfg_.minLevel / cfg_.noiseRatio;
}

bool VoiceActivity::push(float peak) {
    const uint32_t f = frame_++;
    const float threshold = noise_ * cfg_.noiseRatio > cfg_.minLevel ? noise_ * cfg_.noiseRatio : cfg_.minLevel;
    const bool loud = peak >= threshold;
    if (!inBurst_) {
        if (loud) {
            inBurst_ = true;
            start_ = lastLoud_ = f;
        } else {
            noise_ = noise_ * 0.95f + peak * 0.05f;  // follow the room's quiet level
        }
        return false;
    }
    if (int(f - start_) > cfg_.maxFrames) {
        // Longer than any wake word: a fan, music or talk. Let the quiet level rise towards it,
        // so a steady sound stops counting as loud and real words stand out above it again.
        noise_ = noise_ * 0.95f + peak * 0.05f;
    }
    if (loud) {
        lastLoud_ = f;
        return false;
    }
    if (int(f - lastLoud_) < cfg_.endFrames) return false;
    inBurst_ = false;
    const int length = int(lastLoud_ - start_) + 1;
    if (length < cfg_.minFrames || length > cfg_.maxFrames) return false;
    length_ = length;
    return true;
}

}  // namespace voice
}  // namespace hd
