// Home Deck Voice — the taught words in flash, and matching against them.
//
// Kept in /voice_words.bin on Home Deck's LittleFS partition (next to
// config.json), written atomically (temp file + rename). Owned by the UI task.
// Matching is tiny-voice's rule: cosine similarity to every word, accept the
// best only if it reaches the threshold AND beats the runner-up by the margin.
#pragma once

#include "tiny_voice.h"
#include "voice/WordCodec.h"

namespace hd {
namespace voice {

static_assert(kDim == tv::kEmbeddingDim, "word fingerprints must match the encoder's embedding size");

class WordStore {
public:
    bool begin();  // allocates the list (PSRAM) and loads it; LittleFS must be mounted
    const WordList& list() const { return *list_; }
    int count() const { return list_->count; }
    const Word& at(int i) const { return list_->words[i]; }
    WordList& edit() { return *list_; }  // change, then save()
    bool save();
    const char* loadStatus() const { return toString(load_); }

    // scores must hold kMaxWords floats.
    tv::Decision match(const float* embedding, float* scores) const;
    // Most similar other word to a new fingerprint (-1 when there is none).
    int closest(const float* prototype, float& similarity, const char* excludeId) const;

    float threshold() const { return tv::kDefaultThreshold; }
    float margin() const { return tv::kDefaultMargin; }

    // Hands-free: the wake word (its own file, /voice_wake.bin, so builds without hands-free
    // never see it) and the settings in /voice_settings.json.
    bool hasWake() const { return hasWake_; }
    const Word& wake() const { return wake_; }
    bool setWake(const Word& w);
    bool clearWake();
    bool handsFree() const { return handsFree_; }
    bool setHandsFree(bool on);
    float wakeThreshold() const { return wakeThreshold_; }
    bool setWakeThreshold(float t);
    static constexpr float kWakeMin = 0.80f, kWakeMax = 0.95f, kWakeDefault = 0.85f;

private:
    WordList* list_ = nullptr;
    WordsLoad load_ = WordsLoad::Empty;
    Word wake_;
    bool hasWake_ = false;
    bool handsFree_ = false;
    float wakeThreshold_ = kWakeDefault;
    bool saveSettings();
    bool saveWake();
    void loadHandsFree();
};

WordStore& words();

}  // namespace voice
}  // namespace hd
