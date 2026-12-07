// Home Deck Voice word file tests: round-trip, corruption, other model, IDs, names.
#include <unity.h>

#include <cstring>
#include <memory>
#include <string>

#include "voice/WordCodec.h"

using namespace hd;
using namespace hd::voice;

void setUp() {}
void tearDown() {}

static const char* kModel = "ge2e-64@11200";

static Word makeWord(WordList& list, const char* name, const char* device, WordAction a, float seed) {
    Word w;
    list.allocateId(w.id, sizeof(w.id));
    copyStr(w.name, name);
    copyStr(w.deviceId, device);
    w.action = a;
    w.takes = 8;
    for (int d = 0; d < kDim; ++d) w.prototype[d] = seed + d * 0.001f - (d % 3 ? 0.5f : 0.0f);
    return w;
}

void test_roundtrip_is_exact() {
    auto list = std::make_unique<WordList>();
    list->put(makeWord(*list, "Desk lamp", "shellyplugus-a0a3b3b8f200", WordAction::Off, 0.1f));
    list->put(makeWord(*list, "Fan", "bf00000000000000bbbb", WordAction::Toggle, -0.3f));
    list->put(makeWord(*list, "Lights on", "bf00000000000000aaaa", WordAction::On, 0.7f));
    const std::string blob = encodeWords(*list, kModel);

    auto back = std::make_unique<WordList>();
    TEST_ASSERT_EQUAL(int(WordsLoad::Ok),
                      int(decodeWords(reinterpret_cast<const uint8_t*>(blob.data()), blob.size(), kModel, *back)));
    TEST_ASSERT_EQUAL_UINT16(3, back->count);
    TEST_ASSERT_EQUAL_UINT32(list->nextId, back->nextId);
    for (int i = 0; i < 3; ++i) {
        TEST_ASSERT_EQUAL_STRING(list->words[i].id, back->words[i].id);
        TEST_ASSERT_EQUAL_STRING(list->words[i].name, back->words[i].name);
        TEST_ASSERT_EQUAL_STRING(list->words[i].deviceId, back->words[i].deviceId);
        TEST_ASSERT_EQUAL(int(list->words[i].action), int(back->words[i].action));
        TEST_ASSERT_EQUAL_UINT8(8, back->words[i].takes);
        // Bit for bit: the fingerprint is stored as raw float32.
        TEST_ASSERT_EQUAL_MEMORY(list->words[i].prototype, back->words[i].prototype, sizeof(float) * kDim);
    }
    TEST_ASSERT_TRUE(blob == encodeWords(*back, kModel));  // byte for byte
}

void test_empty_file_and_list() {
    auto list = std::make_unique<WordList>();
    TEST_ASSERT_EQUAL(int(WordsLoad::Empty), int(decodeWords(nullptr, 0, kModel, *list)));
    const std::string blob = encodeWords(*list, kModel);
    TEST_ASSERT_EQUAL(int(WordsLoad::Ok),
                      int(decodeWords(reinterpret_cast<const uint8_t*>(blob.data()), blob.size(), kModel, *list)));
    TEST_ASSERT_EQUAL_UINT16(0, list->count);
}

void test_rejects_corruption_and_truncation() {
    auto list = std::make_unique<WordList>();
    list->put(makeWord(*list, "Desk lamp", "dev1", WordAction::On, 0.2f));
    std::string blob = encodeWords(*list, kModel);
    auto out = std::make_unique<WordList>();

    std::string flipped = blob;
    flipped[60] ^= 0x01;  // inside the record
    TEST_ASSERT_EQUAL(int(WordsLoad::Corrupt),
                      int(decodeWords(reinterpret_cast<const uint8_t*>(flipped.data()), flipped.size(), kModel, *out)));
    TEST_ASSERT_EQUAL_UINT16(0, out->count);

    const std::string cut = blob.substr(0, blob.size() - 10);
    TEST_ASSERT_EQUAL(int(WordsLoad::Corrupt),
                      int(decodeWords(reinterpret_cast<const uint8_t*>(cut.data()), cut.size(), kModel, *out)));
    TEST_ASSERT_EQUAL(int(WordsLoad::Corrupt),
                      int(decodeWords(reinterpret_cast<const uint8_t*>("garbage"), 7, kModel, *out)));
}

void test_refuses_another_models_fingerprints() {
    auto list = std::make_unique<WordList>();
    list->put(makeWord(*list, "Desk lamp", "dev1", WordAction::On, 0.2f));
    const std::string blob = encodeWords(*list, "some-other-model@1");
    auto out = std::make_unique<WordList>();
    TEST_ASSERT_EQUAL(int(WordsLoad::OtherModel),
                      int(decodeWords(reinterpret_cast<const uint8_t*>(blob.data()), blob.size(), kModel, *out)));
    TEST_ASSERT_EQUAL_UINT16(0, out->count);
}

void test_ids_are_never_reused() {
    auto list = std::make_unique<WordList>();
    list->put(makeWord(*list, "One", "d", WordAction::On, 0));
    list->put(makeWord(*list, "Two", "d", WordAction::On, 0));
    TEST_ASSERT_EQUAL_STRING("word_001", list->words[0].id);
    TEST_ASSERT_EQUAL_STRING("word_002", list->words[1].id);
    TEST_ASSERT_TRUE(list->remove("word_002"));
    Word three = makeWord(*list, "Three", "d", WordAction::Off, 0);
    TEST_ASSERT_EQUAL_STRING("word_003", three.id);
    // The counter survives a save and load.
    const std::string blob = encodeWords(*list, kModel);
    auto back = std::make_unique<WordList>();
    decodeWords(reinterpret_cast<const uint8_t*>(blob.data()), blob.size(), kModel, *back);
    Word four;
    back->allocateId(four.id, sizeof(four.id));
    TEST_ASSERT_EQUAL_STRING("word_004", four.id);
}

void test_put_replaces_same_id_and_respects_limit() {
    auto list = std::make_unique<WordList>();
    Word w = makeWord(*list, "Lamp", "d1", WordAction::On, 0);
    TEST_ASSERT_EQUAL_INT(0, list->put(w));
    copyStr(w.name, "Lamp again");
    w.action = WordAction::Off;
    TEST_ASSERT_EQUAL_INT(0, list->put(w));  // teach again / rename keeps the slot
    TEST_ASSERT_EQUAL_UINT16(1, list->count);
    TEST_ASSERT_EQUAL_STRING("Lamp again", list->words[0].name);
    for (int i = 1; i < kMaxWords; ++i) {
        char name[16];
        snprintf(name, sizeof(name), "w%d", i);
        TEST_ASSERT_TRUE(list->put(makeWord(*list, name, "d", WordAction::On, 0)) >= 0);
    }
    TEST_ASSERT_EQUAL_INT(-1, list->put(makeWord(*list, "one too many", "d", WordAction::On, 0)));
    const std::string blob = encodeWords(*list, kModel);
    auto back = std::make_unique<WordList>();
    TEST_ASSERT_EQUAL(int(WordsLoad::Ok),
                      int(decodeWords(reinterpret_cast<const uint8_t*>(blob.data()), blob.size(), kModel, *back)));
    TEST_ASSERT_EQUAL_UINT16(kMaxWords, back->count);
}

void test_names_compare_without_case() {
    auto list = std::make_unique<WordList>();
    list->put(makeWord(*list, "Desk Lamp", "d", WordAction::On, 0));
    TEST_ASSERT_TRUE(list->nameTaken("desk lamp"));
    TEST_ASSERT_FALSE(list->nameTaken("desk lamp", "word_001"));  // renaming itself
    TEST_ASSERT_FALSE(list->nameTaken("Fan"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_roundtrip_is_exact);
    RUN_TEST(test_empty_file_and_list);
    RUN_TEST(test_rejects_corruption_and_truncation);
    RUN_TEST(test_refuses_another_models_fingerprints);
    RUN_TEST(test_ids_are_never_reused);
    RUN_TEST(test_put_replaces_same_id_and_respects_limit);
    RUN_TEST(test_names_compare_without_case);
    return UNITY_END();
}
