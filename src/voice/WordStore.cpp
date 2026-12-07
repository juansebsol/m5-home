#include "voice/WordStore.h"

#include <LittleFS.h>
#include <esp_heap_caps.h>

#include <new>
#include <vector>

#include "core/Log.h"

namespace hd {
namespace voice {

namespace {
constexpr const char* kPath = "/voice_words.bin";
constexpr const char* kTmp = "/voice_words.tmp";
constexpr const char* kBad = "/voice_words.bad";
}  // namespace

WordStore& words() {
    static WordStore s;
    return s;
}

bool WordStore::begin() {
    if (!list_) {
        void* mem = heap_caps_malloc(sizeof(WordList), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!mem) mem = malloc(sizeof(WordList));
        if (!mem) return false;
        list_ = new (mem) WordList();
    }
    std::vector<uint8_t> data;
    if (File f = LittleFS.open(kPath, "r")) {
        data.resize(f.size());
        const size_t n = data.empty() ? 0 : f.read(data.data(), data.size());
        data.resize(n);
        f.close();
    }
    load_ = decodeWords(data.data(), data.size(), tv::kModelName, *list_);
    if (load_ == WordsLoad::Corrupt || load_ == WordsLoad::OtherModel) {
        // Keep the old file for inspection; start empty rather than half-loaded.
        LittleFS.remove(kBad);
        LittleFS.rename(kPath, kBad);
    }
    HD_LOG("VOICE", "Words %s: %u taught (file %u bytes, model %s)", toString(load_), list_->count,
           unsigned(data.size()), tv::kModelName);
    return true;
}

bool WordStore::save() {
    const std::string blob = encodeWords(*list_, tv::kModelName);
    File f = LittleFS.open(kTmp, "w");
    if (!f) {
        HD_LOGE("Could not write %s", kTmp);
        return false;
    }
    const size_t n = f.write(reinterpret_cast<const uint8_t*>(blob.data()), blob.size());
    f.close();
    if (n != blob.size()) {
        LittleFS.remove(kTmp);
        HD_LOGE("Words not saved: flash full?");
        return false;
    }
    LittleFS.remove(kPath);
    const bool ok = LittleFS.rename(kTmp, kPath);
    HD_LOG("VOICE", "Words saved (%u, %u bytes)", list_->count, unsigned(blob.size()));
    return ok;
}

tv::Decision WordStore::match(const float* embedding, float* scores) const {
    for (int i = 0; i < list_->count; ++i) scores[i] = tv::dot(embedding, list_->words[i].prototype);
    return tv::decide(scores, list_->count, threshold(), margin());
}

int WordStore::closest(const float* prototype, float& similarity, const char* excludeId) const {
    int best = -1;
    similarity = -2.0f;
    for (int i = 0; i < list_->count; ++i) {
        if (excludeId && !strcmp(list_->words[i].id, excludeId)) continue;
        const float s = tv::dot(prototype, list_->words[i].prototype);
        if (s > similarity) {
            similarity = s;
            best = i;
        }
    }
    return best;
}

}  // namespace voice
}  // namespace hd
