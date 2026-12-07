#include "voice/WordStore.h"

#include <ArduinoJson.h>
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
constexpr const char* kWakePath = "/voice_wake.bin";
constexpr const char* kSettingsPath = "/voice_settings.json";

std::vector<uint8_t> readFile(const char* path) {
    std::vector<uint8_t> data;
    if (File f = LittleFS.open(path, "r")) {
        data.resize(f.size());
        const size_t n = data.empty() ? 0 : f.read(data.data(), data.size());
        data.resize(n);
        f.close();
    }
    return data;
}

// Temp file + rename, like Home Deck's config.json.
bool writeFile(const char* path, const uint8_t* data, size_t len) {
    std::string tmp = std::string(path) + ".tmp";
    File f = LittleFS.open(tmp.c_str(), "w");
    if (!f) return false;
    const size_t n = f.write(data, len);
    f.close();
    if (n != len) {
        LittleFS.remove(tmp.c_str());
        return false;
    }
    LittleFS.remove(path);
    return LittleFS.rename(tmp.c_str(), path);
}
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
    loadHandsFree();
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

namespace hd {
namespace voice {

// ---------------------------------------------------------------- hands-free

namespace {
WordList* tempList() {  // ~21 KB, PSRAM: only while reading or writing the wake file
    void* mem = heap_caps_malloc(sizeof(WordList), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return mem ? new (mem) WordList() : nullptr;
}
}  // namespace

void WordStore::loadHandsFree() {
    std::vector<uint8_t> data = readFile(kWakePath);
    hasWake_ = false;
    if (WordList* l = tempList()) {
        const WordsLoad r = decodeWords(data.data(), data.size(), tv::kModelName, *l);
        if (r == WordsLoad::Ok && l->count == 1) {
            wake_ = l->words[0];
            hasWake_ = true;
        } else if (r != WordsLoad::Empty) {
            HD_LOGE("Wake word file unusable (%s); hands-free needs a new wake word", toString(r));
        }
        free(l);
    }
    data = readFile(kSettingsPath);
    JsonDocument doc;
    if (!data.empty() && !deserializeJson(doc, data.data(), data.size())) {
        handsFree_ = doc["handsFree"] | false;
        const float t = doc["wakeThreshold"] | kWakeDefault;
        wakeThreshold_ = t < kWakeMin ? kWakeMin : t > kWakeMax ? kWakeMax : t;
    }
    HD_LOG("VOICE", "Hands-free %s; wake word %s%s%s; wake strictness %.2f", handsFree_ ? "on" : "off",
           hasWake_ ? "\"" : "", hasWake_ ? wake_.name : "not taught", hasWake_ ? "\"" : "", wakeThreshold_);
}

bool WordStore::saveWake() {
    WordList* l = tempList();
    if (!l) return false;
    if (hasWake_) {
        l->words[0] = wake_;
        l->count = 1;
    }
    const std::string blob = encodeWords(*l, tv::kModelName);
    free(l);
    const bool ok = hasWake_ ? writeFile(kWakePath, reinterpret_cast<const uint8_t*>(blob.data()), blob.size())
                             : (LittleFS.remove(kWakePath), true);
    HD_LOG("VOICE", "Wake word %s", hasWake_ ? (ok ? "saved" : "NOT saved") : "deleted");
    return ok;
}

bool WordStore::saveSettings() {
    JsonDocument doc;
    doc["handsFree"] = handsFree_;
    doc["wakeThreshold"] = wakeThreshold_;
    std::string json;
    serializeJson(doc, json);
    return writeFile(kSettingsPath, reinterpret_cast<const uint8_t*>(json.data()), json.size());
}

bool WordStore::setWake(const Word& w) {
    wake_ = w;
    hasWake_ = true;
    return saveWake();
}

bool WordStore::clearWake() {
    hasWake_ = false;
    wake_ = Word();
    return saveWake();
}

bool WordStore::setHandsFree(bool on) {
    handsFree_ = on;
    HD_LOG("VOICE", "Hands-free %s", on ? "on" : "off");
    return saveSettings();
}

bool WordStore::setWakeThreshold(float t) {
    wakeThreshold_ = t < kWakeMin ? kWakeMin : t > kWakeMax ? kWakeMax : t;
    return saveSettings();
}

}  // namespace voice
}  // namespace hd
