// Home Deck Voice speech-burst detector tests (wake word gating).
#include <unity.h>

#include "voice/VoiceActivity.h"

using namespace hd::voice;

void setUp() {}
void tearDown() {}

// Pushes `n` frames at `peak`; returns how many bursts were reported.
static int feed(VoiceActivity& va, int n, float peak) {
    int events = 0;
    for (int i = 0; i < n; ++i) events += va.push(peak) ? 1 : 0;
    return events;
}

void test_silence_reports_nothing() {
    VoiceActivity va;
    TEST_ASSERT_EQUAL_INT(0, feed(va, 500, 0.001f));
}

void test_a_word_is_reported_with_its_position() {
    VoiceActivity va;
    TEST_ASSERT_EQUAL_INT(0, feed(va, 50, 0.002f));
    TEST_ASSERT_EQUAL_INT(0, feed(va, 30, 0.2f));  // 600 ms of speech
    TEST_ASSERT_EQUAL_INT(1, feed(va, 20, 0.002f));
    TEST_ASSERT_EQUAL_UINT32(50, va.burstStart());
    TEST_ASSERT_EQUAL_INT(30, va.burstFrames());
}

void test_reported_only_after_300_ms_of_quiet() {
    VoiceActivity va;
    feed(va, 10, 0.002f);
    feed(va, 20, 0.2f);
    TEST_ASSERT_EQUAL_INT(0, feed(va, 14, 0.002f));
    TEST_ASSERT_EQUAL_INT(1, feed(va, 1, 0.002f));
}

void test_syllables_with_short_gaps_are_one_burst() {
    VoiceActivity va;
    feed(va, 20, 0.002f);
    feed(va, 10, 0.25f);  // "Hey"
    feed(va, 5, 0.003f);  // 100 ms gap
    feed(va, 12, 0.2f);   // "Deck"
    TEST_ASSERT_EQUAL_INT(1, feed(va, 20, 0.002f));
    TEST_ASSERT_EQUAL_INT(27, va.burstFrames());
}

void test_clicks_and_long_talk_are_ignored() {
    VoiceActivity va;
    feed(va, 20, 0.002f);
    TEST_ASSERT_EQUAL_INT(0, feed(va, 3, 0.5f) + feed(va, 30, 0.002f));    // 60 ms click
    TEST_ASSERT_EQUAL_INT(0, feed(va, 200, 0.3f) + feed(va, 30, 0.002f));  // 4 s of talk
}

void test_words_still_heard_over_a_steady_fan() {
    VoiceActivity va;
    TEST_ASSERT_EQUAL_INT(0, feed(va, 400, 0.05f));  // 8 s of fan noise, above minLevel
    TEST_ASSERT_EQUAL_INT(0, feed(va, 30, 0.3f));    // a word over the fan
    TEST_ASSERT_EQUAL_INT(1, feed(va, 20, 0.05f));
    TEST_ASSERT_EQUAL_INT(30, va.burstFrames());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_silence_reports_nothing);
    RUN_TEST(test_a_word_is_reported_with_its_position);
    RUN_TEST(test_reported_only_after_300_ms_of_quiet);
    RUN_TEST(test_syllables_with_short_gaps_are_one_burst);
    RUN_TEST(test_clicks_and_long_talk_are_ignored);
    RUN_TEST(test_words_still_heard_over_a_steady_fan);
    return UNITY_END();
}
