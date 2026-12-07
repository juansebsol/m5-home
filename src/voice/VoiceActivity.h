// Home Deck Voice — finds short bursts of speech in the always-on microphone
// stream, so the wake-word model only runs when someone has just said
// something about as long as a wake word.
//
// Fed one number per 20 ms frame (the frame's peak, 0..1 of full scale). A
// frame is loud above max(minLevel, noise x noiseRatio), where `noise` follows
// the room's quiet level. A burst ends after endFrames of quiet; it is reported
// only if it lasted minFrames..maxFrames, so clicks and long talk (TV, a
// conversation) never reach the model.
//
// Pure C++: unit-tested on the host (test/native/test_voice_activity).
#pragma once

#include <cstdint>

namespace hd {
namespace voice {

struct ActivityConfig {
    float minLevel = 0.02f;   // never call a frame loud below this
    float noiseRatio = 3.0f;  // ... or below this multiple of the quiet level
    int minFrames = 12;       // 240 ms
    int maxFrames = 60;       // 1.2 s
    int endFrames = 15;       // 300 ms of quiet ends a burst
};

class VoiceActivity {
public:
    explicit VoiceActivity(const ActivityConfig& c = ActivityConfig()) : cfg_(c) { reset(); }

    // One 20 ms frame. True when a wake-word-sized burst has just ended.
    bool push(float peak);
    void reset();

    uint32_t frames() const { return frame_; }       // frames pushed since reset
    uint32_t burstStart() const { return start_; }   // first loud frame of the last reported burst
    int burstFrames() const { return length_; }      // its length, first to last loud frame
    float noise() const { return noise_; }

private:
    ActivityConfig cfg_;
    uint32_t frame_ = 0;
    bool inBurst_ = false;
    uint32_t start_ = 0;
    uint32_t lastLoud_ = 0;
    int length_ = 0;
    float noise_ = 0;
};

}  // namespace voice
}  // namespace hd
