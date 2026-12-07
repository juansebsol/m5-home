#include "voice/WordCodec.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace hd {
namespace voice {

// File layout, little-endian, independent of struct padding:
//   "HDVW" | format u16 | dim u16 | count u16 | 0 u16 | nextId u32 | model char[24]
//   count x ( id char[12] | name char[24] | deviceId char[32] | action u8 | takes u8 | prototype f32[64] )
//   crc32 u32 of everything before it
namespace {
constexpr char kMagic[4] = {'H', 'D', 'V', 'W'};
constexpr uint16_t kFormat = 1;
constexpr size_t kModelLen = 24;
constexpr size_t kHeaderSize = 4 + 2 + 2 + 2 + 2 + 4 + kModelLen;
constexpr size_t kRecordSize = kWordIdLen + kWordNameLen + kIdLen + 1 + 1 + kDim * 4;

void put16(std::string& s, uint16_t v) {
    s.push_back(char(v & 0xFF));
    s.push_back(char(v >> 8));
}
void put32(std::string& s, uint32_t v) {
    for (int i = 0; i < 4; ++i) s.push_back(char((v >> (8 * i)) & 0xFF));
}
void putChars(std::string& s, const char* text, size_t n) {
    const size_t len = strnlen(text, n - 1);
    s.append(text, len);
    s.append(n - len, '\0');
}
uint16_t get16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
// Copies a fixed field and reports whether it held a terminated, non-empty string.
bool getChars(char* out, const uint8_t* p, size_t n) {
    memcpy(out, p, n);
    const bool terminated = memchr(p, 0, n) != nullptr;
    out[n - 1] = '\0';
    return terminated && out[0];
}
}  // namespace

const char* actionLabel(WordAction a) {
    switch (a) {
        case WordAction::On: return "On";
        case WordAction::Off: return "Off";
        default: return "Toggle";
    }
}

const char* actionVerb(WordAction a) {
    switch (a) {
        case WordAction::On: return "on";
        case WordAction::Off: return "off";
        default: return "toggle";
    }
}

const char* toString(WordsLoad r) {
    switch (r) {
        case WordsLoad::Ok: return "ok";
        case WordsLoad::Empty: return "empty";
        case WordsLoad::Corrupt: return "corrupt";
        case WordsLoad::OtherModel: return "made by another voice model";
    }
    return "?";
}

int WordList::find(const char* id) const {
    for (int i = 0; i < count; ++i) {
        if (!strcmp(words[i].id, id)) return i;
    }
    return -1;
}

bool WordList::nameTaken(const char* name, const char* exceptId) const {
    for (int i = 0; i < count; ++i) {
        if (exceptId && !strcmp(words[i].id, exceptId)) continue;
        if (!strcasecmp(words[i].name, name)) return true;
    }
    return false;
}

void WordList::allocateId(char* out, size_t cap) {
    if (nextId < 1) nextId = 1;
    do {
        snprintf(out, cap, "word_%03u", unsigned(nextId++));
    } while (find(out) >= 0);
}

int WordList::put(const Word& w) {
    int i = find(w.id);
    if (i < 0) {
        if (count >= kMaxWords) return -1;
        i = count++;
    }
    words[i] = w;
    // Keep the counter ahead of every ID in use, so it is never handed out twice.
    if (!strncmp(w.id, "word_", 5)) {
        const unsigned long n = strtoul(w.id + 5, nullptr, 10);
        if (n >= nextId) nextId = uint32_t(n + 1);
    }
    return i;
}

bool WordList::remove(const char* id) {
    const int i = find(id);
    if (i < 0) return false;
    for (int k = i; k + 1 < count; ++k) words[k] = words[k + 1];
    --count;
    words[count] = Word();
    return true;
}

uint32_t crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

std::string encodeWords(const WordList& list, const char* model) {
    std::string s;
    s.reserve(kHeaderSize + list.count * kRecordSize + 4);
    s.append(kMagic, 4);
    put16(s, kFormat);
    put16(s, uint16_t(kDim));
    put16(s, list.count);
    put16(s, 0);
    put32(s, list.nextId);
    putChars(s, model, kModelLen);
    for (int i = 0; i < list.count; ++i) {
        const Word& w = list.words[i];
        putChars(s, w.id, kWordIdLen);
        putChars(s, w.name, kWordNameLen);
        putChars(s, w.deviceId, kIdLen);
        s.push_back(char(w.action));
        s.push_back(char(w.takes));
        for (int d = 0; d < kDim; ++d) {
            uint32_t bits;
            memcpy(&bits, &w.prototype[d], 4);
            put32(s, bits);
        }
    }
    put32(s, crc32(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
    return s;
}

WordsLoad decodeWords(const uint8_t* data, size_t len, const char* model, WordList& out) {
    out.count = 0;
    out.nextId = 1;
    if (len == 0) return WordsLoad::Empty;
    if (!data || len < kHeaderSize + 4 || memcmp(data, kMagic, 4) != 0) return WordsLoad::Corrupt;
    if (get32(data + len - 4) != crc32(data, len - 4)) return WordsLoad::Corrupt;
    const uint16_t format = get16(data + 4);
    const uint16_t dim = get16(data + 6);
    const uint16_t count = get16(data + 8);
    if (format != kFormat || dim != kDim || count > kMaxWords) return WordsLoad::Corrupt;
    if (len != kHeaderSize + size_t(count) * kRecordSize + 4) return WordsLoad::Corrupt;
    char fileModel[kModelLen];
    if (!getChars(fileModel, data + 16, kModelLen)) return WordsLoad::Corrupt;
    if (strcmp(fileModel, model) != 0) return WordsLoad::OtherModel;

    const uint32_t nextId = get32(data + 12);
    const uint8_t* p = data + kHeaderSize;
    for (uint16_t i = 0; i < count; ++i, p += kRecordSize) {
        Word& w = out.words[i];
        w = Word();
        bool ok = getChars(w.id, p, kWordIdLen);
        ok = getChars(w.name, p + kWordIdLen, kWordNameLen) && ok;
        ok = getChars(w.deviceId, p + kWordIdLen + kWordNameLen, kIdLen) && ok;
        const uint8_t* q = p + kWordIdLen + kWordNameLen + kIdLen;
        if (!ok || q[0] > uint8_t(WordAction::Off)) {
            for (uint16_t k = 0; k <= i; ++k) out.words[k] = Word();
            return WordsLoad::Corrupt;
        }
        w.action = WordAction(q[0]);
        w.takes = q[1];
        for (int d = 0; d < kDim; ++d) {
            const uint32_t bits = get32(q + 2 + 4 * d);
            memcpy(&w.prototype[d], &bits, 4);
        }
    }
    out.count = count;
    out.nextId = nextId ? nextId : 1;
    return WordsLoad::Ok;
}

}  // namespace voice
}  // namespace hd
