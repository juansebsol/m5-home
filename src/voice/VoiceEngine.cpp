#include "voice/VoiceEngine.h"

#include <Arduino.h>
#include <M5Unified.h>
#include <esp_heap_caps.h>

#include <cmath>
#include <cstdlib>
#include <cstring>

#include "core/Log.h"

namespace hd {
namespace voice {

namespace {
constexpr int kWorkSamples = kWakeCommandChunks * 1600;  // the longest audio embed() sees: 2.5 s
static_assert(kWorkSamples >= kRecordSamples, "the work buffer holds a push-to-talk recording too");
}  // namespace

VoiceEngine& engine() {
    static VoiceEngine e;
    return e;
}

bool VoiceEngine::allocate(bool internalFirst) {
    if (!scratch_) {
        if (internalFirst) {
            scratch_ = static_cast<tv::EncoderScratch*>(
                heap_caps_malloc(sizeof(tv::EncoderScratch), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        }
        scratchInternal_ = scratch_ != nullptr;
        if (!scratch_) {
            scratch_ = static_cast<tv::EncoderScratch*>(
                heap_caps_malloc(sizeof(tv::EncoderScratch), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
    }
    if (!recording_) {
        recording_ = static_cast<int16_t*>(
            heap_caps_malloc(kWorkSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (!features_) {  // internal RAM is short in the full Home Deck build
        features_ = static_cast<uint8_t*>(heap_caps_malloc(tv::kFeatureSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    return ready();
}

bool VoiceEngine::startMic() {
    // Each finished chunk of the always-on stream queues the next one from the microphone's own
    // task (set before the first record(), as M5Unified requires).
    M5.Mic.setBufferReleaseCallback(this, onRelease);
    // On the Core2 the speaker and microphone share I2S; the speaker is never started.
    const bool ok = M5.Mic.isEnabled() && M5.Mic.begin();
    HD_LOG("VOICE", "Microphone %s", ok ? "ready (16 kHz)" : "failed to start");
    return ok;
}

// Peak over the last 50 ms the recorder has certainly written (lagging 100 ms
// behind the clock), as in tiny-voice's demo.
float VoiceEngine::recentPeak(uint32_t elapsedMs) const {
    const int perMs = tv::kSampleRate / 1000;
    int endMs = int(elapsedMs) - 100;
    if (endMs < 0) endMs = 0;
    if (endMs > kRecordSamples / perMs) endMs = kRecordSamples / perMs;
    const int end = endMs * perMs;
    int peak = 0;
    for (int i = end - 50 * perMs < 0 ? 0 : end - 50 * perMs; i < end; ++i) {
        const int v = abs(int(recording_[i]));
        if (v > peak) peak = v;
    }
    return peak / 32768.0f;
}

bool VoiceEngine::record(uint32_t& recordMs) {
    memset(recording_, 0, kRecordSamples * sizeof(int16_t));  // the meter never shows the previous clip
    len_ = kRecordSamples;
    level_ = 0;
    progress_ = 0;
    const uint32_t start = millis();
    if (!M5.Mic.record(recording_, kRecordSamples, tv::kSampleRate)) return false;
    recordingNow_ = true;
    constexpr float kClipMs = kRecordSamples * 1000.0f / tv::kSampleRate;
    while (M5.Mic.isRecording()) {
        const uint32_t elapsed = millis() - start;
        const float p = elapsed / kClipMs;
        progress_ = uint16_t(p >= 1.0f ? 1000 : p * 1000);
        const float lv = recentPeak(elapsed);
        level_ = uint16_t(lv >= 1.0f ? 1000 : lv * 1000);
        vTaskDelay(pdMS_TO_TICKS(20));
        if (millis() - start > 4000) break;  // never hang the voice task on a stuck microphone
    }
    recordingNow_ = false;
    progress_ = 1000;
    recordMs = millis() - start;
    return !M5.Mic.isRecording();
}

float VoiceEngine::peak() const {
    int p = 0;
    for (size_t i = 0; i < len_; ++i) {
        const int v = abs(int(recording_[i]));
        if (v > p) p = v;
    }
    return p / 32768.0f;
}

void VoiceEngine::embed(float* embedding, CaptureTiming& t) {
    const size_t start = tv::loudestWindowStart(recording_, len_);
    uint32_t t0 = micros();
    tv::logMelU8(recording_ + start, tv::kClipSamples, features_);
    t.frontendUs = micros() - t0;
    t0 = micros();
    tv::embed(features_, embedding, scratch_);
    t.encoderUs = micros() - t0;
}

void VoiceEngine::fillSynthetic() {
    // Same signal as tiny-voice's `bench`, so the two builds' numbers compare.
    len_ = kRecordSamples;
    uint32_t seed = 1;
    for (int i = 0; i < kRecordSamples; ++i) {
        seed = seed * 1664525u + 1013904223u;
        recording_[i] = int16_t((int32_t(seed >> 16) - 32768) / 16 + 4000 * sinf(i * 0.25f));
    }
}

}  // namespace voice
}  // namespace hd

namespace hd {
namespace voice {

// ---------------------------------------------------------------- always-on stream (wake word)

namespace {
constexpr int kChunk = 1600;     // 100 ms at 16 kHz
constexpr int kRingChunks = 40;  // 4 s: room for a 2.5 s command window plus what is still being written
constexpr int kFrame = 320;      // 20 ms
constexpr int kInFlight = 2;     // M5.Mic holds two requests and records them back to back
static_assert(kRecordSamples % kChunk == 0, "takeRecent copies whole chunks");
static_assert(kWakeCommandChunks + kInFlight + 8 <= kRingChunks, "the command window must not be overwritten");
}  // namespace

bool VoiceEngine::queueChunk() {
    const uint32_t q = queued_.load();
    if (!M5.Mic.record(ring_ + (q % kRingChunks) * kChunk, kChunk, tv::kSampleRate)) return false;
    queued_.store(q + 1);
    return true;
}

// Microphone task: a chunk is finished. Queue the next at once, so the stream has no gaps even
// while the voice task is busy encoding (record() from here never waits for a slot).
void VoiceEngine::onRelease(void* args, void* data, size_t) {
    auto* e = static_cast<VoiceEngine*>(args);
    const int16_t* p = static_cast<const int16_t*>(data);
    if (!e->ring_ || p < e->ring_ || p >= e->ring_ + kRingChunks * kChunk) return;  // a push-to-talk recording
    e->filled_.fetch_add(1);
    if (e->streaming_.load()) e->queueChunk();
}

bool VoiceEngine::streamStart() {
    if (!ring_) {
        ring_ = static_cast<int16_t*>(
            heap_caps_calloc(kRingChunks * kChunk, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!ring_) return false;
    }
    queued_ = 0;
    filled_ = 0;
    done_ = 0;
    streaming_ = true;
    for (int i = 0; i < kInFlight; ++i) {
        if (!queueChunk()) return false;
    }
    return true;
}

bool VoiceEngine::streamPoll(FrameFn fn, void* ctx) {
    if (!streaming_.load()) return false;
    const uint32_t filled = filled_.load();
    if (filled - done_ > uint32_t(kRingChunks - kInFlight)) done_ = filled - 1;  // fell behind: skip ahead
    while (done_ < filled) {
        const int16_t* c = ring_ + (done_ % kRingChunks) * kChunk;
        for (int f = 0; f < kChunk / kFrame; ++f) {
            int peak = 0;
            for (int i = f * kFrame; i < (f + 1) * kFrame; ++i) {
                const int v = abs(int(c[i]));
                if (v > peak) peak = v;
            }
            fn(peak / 32768.0f, ctx);
        }
        ++done_;
    }
    // The chain broke (a record() from the callback was refused): nothing queued, nothing recording.
    if (queued_.load() == filled_.load() && !M5.Mic.isRecording()) {
        for (int i = 0; i < kInFlight; ++i) {
            if (!queueChunk()) return false;
        }
    }
    return true;
}

void VoiceEngine::streamStop() {
    streaming_ = false;
    const uint32_t start = millis();
    while (M5.Mic.isRecording() && millis() - start < 400) vTaskDelay(pdMS_TO_TICKS(5));
}

void VoiceEngine::takeRecent() {
    constexpr int kChunks = kRecordSamples / kChunk;  // 15
    for (int i = 0; i < kChunks; ++i) {
        int16_t* dst = recording_ + i * kChunk;
        if (done_ < uint32_t(kChunks - i)) {  // the stream is younger than 1.5 s
            memset(dst, 0, kChunk * sizeof(int16_t));
            continue;
        }
        const uint32_t chunk = done_ - kChunks + i;
        memcpy(dst, ring_ + (chunk % kRingChunks) * kChunk, kChunk * sizeof(int16_t));
    }
    len_ = kRecordSamples;
}

bool VoiceEngine::takeFromStream(uint32_t fromChunk, int chunks, uint32_t& recordMs) {
    if (!streaming_.load()) return false;
    const uint32_t start = millis();
    level_ = 0;
    progress_ = 0;
    recordingNow_ = true;
    uint32_t lastFilled = filled_.load();
    uint32_t lastProgressMs = start;
    for (;;) {
        const uint32_t filled = filled_.load();
        // Too late to have all of it (should not happen: the request comes ms after the wake).
        if (filled - fromChunk + kInFlight > uint32_t(kRingChunks)) fromChunk = filled - chunks;
        const uint32_t have = filled > fromChunk ? filled - fromChunk : 0;
        progress_ = uint16_t(have >= uint32_t(chunks) ? 1000 : have * 1000 / chunks);
        if (filled > fromChunk) {  // level: the newest finished chunk
            const int16_t* c = ring_ + ((filled - 1) % kRingChunks) * kChunk;
            int peak = 0;
            for (int i = 0; i < kChunk; ++i) {
                const int v = abs(int(c[i]));
                if (v > peak) peak = v;
            }
            level_ = uint16_t(peak * 1000 / 32768);
        }
        if (have >= uint32_t(chunks)) break;
        if (filled != lastFilled) {
            lastFilled = filled;
            lastProgressMs = millis();
        } else if (millis() - lastProgressMs > 600) {  // the stream stalled
            recordingNow_ = false;
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    for (int i = 0; i < chunks; ++i) {
        memcpy(recording_ + i * kChunk, ring_ + ((fromChunk + i) % kRingChunks) * kChunk, kChunk * sizeof(int16_t));
    }
    len_ = size_t(chunks) * kChunk;
    done_ = filled_.load();  // never check the command itself as a wake word
    recordingNow_ = false;
    progress_ = 1000;
    recordMs = millis() - start;
    return true;
}

}  // namespace voice
}  // namespace hd
