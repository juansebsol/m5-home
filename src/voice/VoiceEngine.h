// Home Deck Voice — microphone and tiny-voice encoder (voice task only).
//
// The same steps as tiny-voice's Core2 demo (firmware/src/main.cpp there):
// record 1.5 s at 16 kHz with M5.Mic, take the loudest 1 s window, compute its
// log-Mel features and run the int8 encoder to get a 64-number fingerprint.
// The recording lives in PSRAM and is overwritten by the next one: audio is
// never saved or sent anywhere.
#pragma once

#include <atomic>
#include <cstdint>

#include "tiny_voice.h"

namespace hd {
namespace voice {

constexpr int kRecordSamples = 24000;  // 1.5 s: room to start talking a little late
// Below this peak (of full scale) nothing was said: tiny-voice's "too quiet" check.
constexpr float kQuietPeak = 0.01f;

struct CaptureTiming {
    uint32_t recordMs = 0;
    uint32_t frontendUs = 0;
    uint32_t encoderUs = 0;
};

class VoiceEngine {
public:
    // Allocates the encoder's 64,000-byte scratch (internal RAM first when
    // internalFirst and a block that big is free, else PSRAM) and the recording
    // buffer (PSRAM). Call first thing at boot.
    bool allocate(bool internalFirst);
    bool scratchInternal() const { return scratchInternal_; }
    bool ready() const { return scratch_ && recording_ && features_; }

    bool startMic();  // voice task
    // Records kRecordSamples; level() and progress() follow it. Blocks ~1.5 s.
    bool record(uint32_t& recordMs);
    float peak() const;  // of the whole recording, 0..1
    void embed(float* embedding, CaptureTiming& t);
    void fillSynthetic();  // deterministic noise + tone, for `bench`

    // Always-on stream for the wake word (voice task). The microphone fills a 3 s ring in
    // PSRAM 100 ms at a time; audio is overwritten as it goes round, never saved.
    using FrameFn = void (*)(float peak, void* ctx);
    bool streamStart();
    // Takes every finished 100 ms chunk, calls fn with each 20 ms frame's peak (0..1), and keeps
    // two chunks queued. False when the microphone stopped taking requests.
    bool streamPoll(FrameFn fn, void* ctx);
    void streamStop();  // waits for the queued chunks (at most ~200 ms)
    bool streaming() const { return streaming_; }
    // Copies the newest 1.5 s of the stream into the recording buffer, for embed().
    void takeRecent();

    // Live meter for the UI task: 0..1000 (level: recent peak, progress: of 1.5 s).
    uint16_t level() const { return level_.load(); }
    uint16_t progress() const { return progress_.load(); }
    bool recording() const { return recordingNow_.load(); }

private:
    float recentPeak(uint32_t elapsedMs) const;
    bool queueChunk();

    int16_t* recording_ = nullptr;
    tv::EncoderScratch* scratch_ = nullptr;
    bool scratchInternal_ = false;
    uint8_t* features_ = nullptr;  // tv::kFeatureSize bytes, PSRAM
    std::atomic<uint16_t> level_{0};
    std::atomic<uint16_t> progress_{0};
    std::atomic<bool> recordingNow_{false};
    int16_t* ring_ = nullptr;  // kRingChunks x kChunk samples, PSRAM
    uint32_t queued_ = 0;     // chunks handed to the microphone
    uint32_t done_ = 0;       // chunks finished and read
    bool streaming_ = false;
};

VoiceEngine& engine();

}  // namespace voice
}  // namespace hd
