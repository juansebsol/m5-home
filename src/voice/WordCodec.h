// Home Deck Voice — taught words and their file format.
//
// A word is a fingerprint of how you say it (the normalised mean of 8 takes'
// 64-number embeddings from the tiny-voice encoder), a name for the screen and
// one action on one device Home Deck saved. No audio is ever stored.
//
// Pure C++ (no Arduino, no tiny-voice), so the file format is unit-tested on
// the host (test/native/test_voice_words).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "devices/DeviceTypes.h"

namespace hd {
namespace voice {

constexpr int kDim = 64;           // tiny-voice embedding size (checked against tv::kEmbeddingDim)
constexpr int kMaxWords = 64;      // a RAM/file-size choice only; accuracy drops past ~20 similar words
constexpr size_t kWordIdLen = 12;  // "word_001"
constexpr size_t kWordNameLen = kNameLen;

enum class WordAction : uint8_t { Toggle = 0, On = 1, Off = 2 };
const char* actionLabel(WordAction a);  // "Toggle", "On", "Off"
const char* actionVerb(WordAction a);   // "toggle", "on", "off" (for "Desk lamp → off")

struct Word {
    char id[kWordIdLen] = {};  // stable; what logs and future features refer to
    char name[kWordNameLen] = {};
    char deviceId[kIdLen] = {};  // a Home Deck DeviceConfig::id
    WordAction action = WordAction::Toggle;
    uint8_t takes = 0;
    float prototype[kDim] = {};
};

struct WordList {
    uint16_t count = 0;
    uint32_t nextId = 1;  // word_NNN counter: a deleted word's ID is never handed out again
    Word words[kMaxWords];

    int find(const char* id) const;
    // True when another word (not `exceptId`) already has this name, ignoring case.
    bool nameTaken(const char* name, const char* exceptId = nullptr) const;
    // Writes the next unused ID ("word_007") into `out` and advances the counter.
    void allocateId(char* out, size_t cap);
    // Adds, or replaces the word with the same id. Returns its index, or -1 when full.
    int put(const Word& w);
    bool remove(const char* id);
};

enum class WordsLoad : uint8_t { Ok, Empty, Corrupt, OtherModel };
const char* toString(WordsLoad r);

// `model` names the encoder that made the fingerprints (tv::kModelName). A file
// written for another model is refused: its fingerprints mean nothing to this one.
std::string encodeWords(const WordList& list, const char* model);
// On anything but Ok, `out` is left empty (never half-loaded).
WordsLoad decodeWords(const uint8_t* data, size_t len, const char* model, WordList& out);

uint32_t crc32(const uint8_t* data, size_t len);

}  // namespace voice
}  // namespace hd
