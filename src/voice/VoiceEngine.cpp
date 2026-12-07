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
            heap_caps_malloc(kRecordSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (!features_) {  // internal RAM is short in the full Home Deck build
        features_ = static_cast<uint8_t*>(heap_caps_malloc(tv::kFeatureSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    return ready();
}

bool VoiceEngine::startMic() {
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
    for (int i = 0; i < kRecordSamples; ++i) {
        const int v = abs(int(recording_[i]));
        if (v > p) p = v;
    }
    return p / 32768.0f;
}

void VoiceEngine::embed(float* embedding, CaptureTiming& t) {
    const size_t start = tv::loudestWindowStart(recording_, kRecordSamples);
    uint32_t t0 = micros();
    tv::logMelU8(recording_ + start, tv::kClipSamples, features_);
    t.frontendUs = micros() - t0;
    t0 = micros();
    tv::embed(features_, embedding, scratch_);
    t.encoderUs = micros() - t0;
}

void VoiceEngine::fillSynthetic() {
    // Same signal as tiny-voice's `bench`, so the two builds' numbers compare.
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
constexpr int kRingChunks = 30;  // 3 s: the newest 1.5 s is always complete and not being written
constexpr int kFrame = 320;      // 20 ms
constexpr int kInFlight = 2;     // M5.Mic takes two requests at a time, back to back without gaps
static_assert(kRecordSamples % kChunk == 0, "takeRecent copies whole chunks");
}  // namespace

bool VoiceEngine::queueChunk() {
    int16_t* p = ring_ + (queued_ % kRingChunks) * kChunk;
    if (!M5.Mic.record(p, kChunk, tv::kSampleRate)) return false;
    ++queued_;
    return true;
}

bool VoiceEngine::streamStart() {
    if (!ring_) {
        ring_ = static_cast<int16_t*>(
            heap_caps_calloc(kRingChunks * kChunk, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!ring_) return false;
    }
    queued_ = done_ = 0;
    streaming_ = true;
    for (int i = 0; i < kInFlight; ++i) {
        if (!queueChunk()) return false;
    }
    return true;
}

bool VoiceEngine::streamPoll(FrameFn fn, void* ctx) {
    if (!streaming_) return false;
    const uint32_t pending = uint32_t(M5.Mic.isRecording());
    while (queued_ - done_ > pending) {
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
    while (queued_ - done_ < uint32_t(kInFlight)) {
        if (!queueChunk()) return false;
    }
    return true;
}

void VoiceEngine::streamStop() {
    const uint32_t start = millis();
    while (M5.Mic.isRecording() && millis() - start < 400) vTaskDelay(pdMS_TO_TICKS(5));
    streaming_ = false;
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
}

}  // namespace voice
}  // namespace hd
