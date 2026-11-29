// Device profile tests: DPS <-> normalised state/command translation.
#include <unity.h>

#include <cstring>

#include "profiles/Profile.h"

using namespace hd;
using namespace hd::profiles;
using hd::tuya::DpValue;
using hd::tuya::Dps;

void setUp() {}
void tearDown() {}

static DeviceCommand command(CommandType t, int32_t v = 0) {
    DeviceCommand c;
    c.type = t;
    c.value = v;
    return c;
}

// The exact DPS payload read from the Room Right Lamp (see spec §7.5).
static Dps rightLampStatus() {
    Dps d;
    d.set(1, DpValue::boolean(true));
    d.set(2, DpValue::string("white"));
    d.set(3, DpValue::integer(255));
    d.set(4, DpValue::integer(101));
    d.set(5, DpValue::string("ff00000000ffff"));
    d.set(6, DpValue::string("00ff0000000000"));
    return d;
}

void test_registry() {
    TEST_ASSERT_NOT_NULL(findProfile("feit-rgbw-v1"));
    TEST_ASSERT_NOT_NULL(findProfile("tuya-fan-generic"));
    TEST_ASSERT_NOT_NULL(findProfile("tuya-switch-generic"));
    TEST_ASSERT_NULL(findProfile("made-up"));
}

void test_colour_encoding_matches_observed_value() {
    // Observed on device: pure red at full saturation/value.
    TEST_ASSERT_EQUAL_STRING("ff00000000ffff", legacy_light::encodeColour(0, 255, 255).c_str());
    uint16_t h;
    uint8_t s, v;
    TEST_ASSERT_TRUE(legacy_light::parseColour("ff00000000ffff", h, s, v));
    TEST_ASSERT_EQUAL_UINT16(0, h);
    TEST_ASSERT_EQUAL_UINT8(255, s);
    TEST_ASSERT_EQUAL_UINT8(255, v);
    // Green (120 deg) and blue (240 deg).
    TEST_ASSERT_EQUAL_STRING("00ff000078ffff", legacy_light::encodeColour(120, 255, 255).c_str());
    TEST_ASSERT_EQUAL_STRING("0000ff00f0ffff", legacy_light::encodeColour(240, 255, 255).c_str());
    TEST_ASSERT_FALSE(legacy_light::parseColour("zz", h, s, v));
}

void test_brightness_range_mapping() {
    TEST_ASSERT_EQUAL_UINT8(100, legacy_light::brightnessToPercent(255));
    TEST_ASSERT_EQUAL_UINT8(0, legacy_light::brightnessToPercent(25));
    TEST_ASSERT_EQUAL_UINT8(0, legacy_light::brightnessToPercent(3));  // clamped
    TEST_ASSERT_EQUAL_INT32(255, legacy_light::percentToBrightness(100));
    TEST_ASSERT_EQUAL_INT32(25, legacy_light::percentToBrightness(0));
    TEST_ASSERT_EQUAL_INT32(140, legacy_light::percentToBrightness(50));
}

void test_feit_apply_status() {
    const IProfile* p = findProfile("feit-rgbw-v1");
    DeviceState st;
    ProfileParams params;
    TEST_ASSERT_TRUE(p->applyDps(rightLampStatus(), params, st));
    TEST_ASSERT_TRUE(st.known);
    TEST_ASSERT_TRUE(st.power);
    TEST_ASSERT_EQUAL(int(LightMode::White), int(st.mode));
    TEST_ASSERT_EQUAL_UINT8(100, st.brightness);
    TEST_ASSERT_EQUAL_UINT8(40, st.colorTemp);  // 101/255
    TEST_ASSERT_EQUAL_UINT16(0, st.hue);
    TEST_ASSERT_EQUAL_UINT8(100, st.saturation);
    // Re-applying identical data reports no change.
    TEST_ASSERT_FALSE(p->applyDps(rightLampStatus(), params, st));
    // Partial push: power off only.
    Dps off;
    off.set(1, DpValue::boolean(false));
    TEST_ASSERT_TRUE(p->applyDps(off, params, st));
    TEST_ASSERT_FALSE(st.power);
    TEST_ASSERT_EQUAL_UINT8(100, st.brightness);
}

void test_feit_commands() {
    const IProfile* p = findProfile("feit-rgbw-v1");
    ProfileParams params;
    DeviceState st;
    p->applyDps(rightLampStatus(), params, st);

    Dps out;
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::TogglePower), params, st, out));
    TEST_ASSERT_EQUAL_UINT32(1, out.size());
    TEST_ASSERT_FALSE(out.get(1)->b);

    out.clear();
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::SetBrightness, 50), params, st, out));
    TEST_ASSERT_EQUAL_INT32(140, out.get(3)->i);
    TEST_ASSERT_NULL(out.get(1));  // already on

    out.clear();
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::SetColorTemp, 100), params, st, out));
    TEST_ASSERT_EQUAL_INT32(255, out.get(4)->i);
    TEST_ASSERT_NULL(out.get(2));  // already white

    // Colour: switches mode and encodes HSV.
    DeviceCommand c = command(CommandType::SetColor, 100);
    c.hue = 240;
    c.saturation = 100;
    out.clear();
    TEST_ASSERT_TRUE(p->buildDps(c, params, st, out));
    TEST_ASSERT_EQUAL_STRING("colour", out.get(2)->s.c_str());
    TEST_ASSERT_EQUAL_STRING("0000ff00f0ffff", out.get(5)->s.c_str());

    // Optimistic application of the built DPS moves the state into colour mode,
    // after which brightness changes go to the colour DP.
    p->applyDps(out, params, st);
    TEST_ASSERT_EQUAL(int(LightMode::Colour), int(st.mode));
    out.clear();
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::SetBrightness, 50), params, st, out));
    TEST_ASSERT_NULL(out.get(3));
    TEST_ASSERT_EQUAL_STRING("00008000f0ff80", out.get(5)->s.c_str());

    // Adjusting a light that is off turns it on.
    st.power = false;
    out.clear();
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::SetColorTemp, 0), params, st, out));
    TEST_ASSERT_TRUE(out.get(1)->b);
    TEST_ASSERT_EQUAL_STRING("white", out.get(2)->s.c_str());

    out.clear();
    TEST_ASSERT_FALSE(p->buildDps(command(CommandType::SetFanSpeed, 1), params, st, out));
}

static ProfileParams fanParams() {
    ProfileParams p;
    p.dpPower = 1;
    p.dpSpeed = 3;
    p.speedIsEnum = true;
    p.speeds.count = 4;
    strcpy(p.speeds.values[0], "level_1");
    strcpy(p.speeds.values[1], "level_2");
    strcpy(p.speeds.values[2], "level_3");
    strcpy(p.speeds.values[3], "level_4");
    p.dpOscillation = 5;
    p.dpMode = 2;
    p.modes.count = 2;
    strcpy(p.modes.values[0], "normal");
    strcpy(p.modes.values[1], "sleep");
    return p;
}

void test_fan_capabilities_follow_params() {
    const IProfile* p = findProfile("tuya-fan-generic");
    ProfileParams none;
    TEST_ASSERT_EQUAL_UINT32(0, p->capabilities(none));
    uint32_t c = p->capabilities(fanParams());
    TEST_ASSERT_TRUE(c & cap::Power);
    TEST_ASSERT_TRUE(c & cap::FanSpeed);
    TEST_ASSERT_TRUE(c & cap::Oscillation);
    TEST_ASSERT_TRUE(c & cap::FanMode);
    TEST_ASSERT_FALSE(c & cap::Timer);
}

void test_fan_enum_speed_roundtrip() {
    const IProfile* p = findProfile("tuya-fan-generic");
    ProfileParams params = fanParams();
    DeviceState st;
    Dps report;
    report.set(1, DpValue::boolean(true));
    report.set(3, DpValue::string("level_3"));
    report.set(5, DpValue::boolean(true));
    report.set(2, DpValue::string("sleep"));
    report.set(99, DpValue::integer(7));  // unknown DP is ignored
    TEST_ASSERT_TRUE(p->applyDps(report, params, st));
    TEST_ASSERT_TRUE(st.power);
    TEST_ASSERT_EQUAL_UINT8(3, st.fanSpeed);
    TEST_ASSERT_TRUE(st.oscillation);
    TEST_ASSERT_EQUAL_UINT8(1, st.fanMode);

    Dps out;
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::SetFanSpeed, 4), params, st, out));
    TEST_ASSERT_EQUAL_STRING("level_4", out.get(3)->s.c_str());
    out.clear();
    TEST_ASSERT_FALSE(p->buildDps(command(CommandType::SetFanSpeed, 5), params, st, out));  // out of range
    TEST_ASSERT_FALSE(p->buildDps(command(CommandType::SetFanSpeed, 0), params, st, out));
    TEST_ASSERT_FALSE(p->buildDps(command(CommandType::SetTimer, 0), params, st, out));      // unmapped
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::SetOscillation, 0), params, st, out));
    TEST_ASSERT_FALSE(out.get(5)->b);
}

void test_fan_integer_speed_range() {
    const IProfile* p = findProfile("tuya-fan-generic");
    ProfileParams params;
    params.dpPower = 1;
    params.dpSpeed = 4;
    params.speedIsEnum = false;
    params.speedMin = 1;
    params.speedMax = 12;
    TEST_ASSERT_TRUE(p->capabilities(params) & cap::FanSpeed);
    DeviceState st;
    Dps report;
    report.set(4, DpValue::integer(7));
    p->applyDps(report, params, st);
    TEST_ASSERT_EQUAL_UINT8(7, st.fanSpeed);
    Dps out;
    TEST_ASSERT_TRUE(p->buildDps(command(CommandType::SetFanSpeed, 12), params, st, out));
    TEST_ASSERT_EQUAL_INT32(12, out.get(4)->i);
}

void test_omnibreeze_preset() {
    ProfileParams p;
    TEST_ASSERT_FALSE(productPreset("unknown", p));
    TEST_ASSERT_TRUE(productPreset("c85duuajuaqjvjaj", p));
    const IProfile* fan = findProfile("tuya-fan-generic");
    const uint32_t caps = fan->capabilities(p);
    TEST_ASSERT_TRUE(caps & cap::Power);
    TEST_ASSERT_TRUE(caps & cap::FanSpeed);
    TEST_ASSERT_TRUE(caps & cap::Oscillation);
    // Recorded status from the real fan.
    Dps d;
    d.set(1, DpValue::boolean(true));
    d.set(2, DpValue::string("0"));
    d.set(3, DpValue::integer(2));
    d.set(5, DpValue::boolean(true));
    d.set(21, DpValue::integer(72));
    d.set(22, DpValue::string("cancel"));
    DeviceState st;
    fan->applyDps(d, p, st);
    TEST_ASSERT_TRUE(st.power);
    TEST_ASSERT_EQUAL_UINT8(2, st.fanSpeed);
    TEST_ASSERT_TRUE(st.oscillation);
    TEST_ASSERT_TRUE(caps & cap::FanMode);
    TEST_ASSERT_EQUAL_UINT8(0, st.fanMode);  // DP2 "0" = Normal
    TEST_ASSERT_EQUAL_STRING("Normal", p.modes.labels[0]);
    Dps sleepDps;
    sleepDps.set(2, DpValue::string("2"));
    fan->applyDps(sleepDps, p, st);
    TEST_ASSERT_EQUAL_STRING("Sleep", p.modes.labels[st.fanMode]);
    Dps out;
    TEST_ASSERT_TRUE(fan->buildDps(command(CommandType::SetOscillation, 0), p, st, out));
    TEST_ASSERT_FALSE(out.get(5)->b);
    TEST_ASSERT_EQUAL_UINT32(1, out.size());
    out.clear();
    TEST_ASSERT_TRUE(fan->buildDps(command(CommandType::SetFanMode, 3), p, st, out));
    TEST_ASSERT_EQUAL_STRING("3", out.get(2)->s.c_str());  // Auto
    TEST_ASSERT_EQUAL_UINT32(1, out.size());
    out.clear();
    TEST_ASSERT_FALSE(fan->buildDps(command(CommandType::SetFanMode, 4), p, st, out));
    out.clear();
    TEST_ASSERT_TRUE(fan->buildDps(command(CommandType::SetFanSpeed, 4), p, st, out));
    TEST_ASSERT_EQUAL_INT32(4, out.get(3)->i);
    TEST_ASSERT_EQUAL_UINT32(1, out.size());  // writes only the verified DP
    out.clear();
    TEST_ASSERT_FALSE(fan->buildDps(command(CommandType::SetFanSpeed, 5), p, st, out));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_registry);
    RUN_TEST(test_colour_encoding_matches_observed_value);
    RUN_TEST(test_brightness_range_mapping);
    RUN_TEST(test_feit_apply_status);
    RUN_TEST(test_feit_commands);
    RUN_TEST(test_fan_capabilities_follow_params);
    RUN_TEST(test_fan_enum_speed_roundtrip);
    RUN_TEST(test_fan_integer_speed_range);
    RUN_TEST(test_omnibreeze_preset);
    return UNITY_END();
}
