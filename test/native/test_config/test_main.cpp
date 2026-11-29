// Configuration codec tests: round-trip, migration, validation, secrets.
#include <unity.h>

#include <cstring>
#include <string>

#include "storage/ConfigCodec.h"

using namespace hd;

void setUp() {}
void tearDown() {}

static const char* kExample = R"({
  "schemaVersion": 1,
  "settings": {"deviceName": "Home Deck", "room": "Bedroom", "displayBrightness": 80,
               "screenTimeoutSeconds": 60, "haptics": false, "ledFeedback": true},
  "devices": [
    {"id": "bf00000000000000aaaa", "name": "Right Lamp", "room": "Bedroom", "type": "light",
     "driver": "tuya-lan", "protocolVersion": "3.1", "lastKnownIp": "192.0.2.10", "port": 6668,
     "profile": "feit-rgbw-v1"},
    {"id": "bf00000000000000bbbb", "name": "Tower Fan", "type": "fan", "driver": "tuya-lan",
     "protocolVersion": "3.4", "profile": "tuya-fan-generic",
     "params": {"power": 1, "speed": 3, "speedValues": ["1","2","3"], "oscillation": 5,
                "mode": 2, "modes": [{"value": "nature", "label": "Breeze"}, "sleep"]}}
  ],
  "scenes": [
    {"id": "bedtime", "name": "Bedtime", "icon": "moon",
     "actions": [{"device": "bf00000000000000aaaa", "power": false},
                 {"device": "bf00000000000000bbbb", "power": true, "speed": 1}]}
  ]
})";

void test_parse_example() {
    AppConfig cfg;
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::Ok), int(configFromJson(kExample, cfg)));
    TEST_ASSERT_EQUAL_STRING("Bedroom", cfg.settings.room);
    TEST_ASSERT_EQUAL_UINT8(80, cfg.settings.displayBrightness);
    TEST_ASSERT_FALSE(cfg.settings.haptics);
    TEST_ASSERT_EQUAL_UINT8(2, cfg.deviceCount);
    const DeviceConfig& lamp = cfg.devices[0];
    TEST_ASSERT_EQUAL_STRING("Right Lamp", lamp.name);
    TEST_ASSERT_EQUAL(int(DeviceType::Light), int(lamp.type));
    TEST_ASSERT_EQUAL_STRING("192.0.2.10", lamp.host);
    TEST_ASSERT_EQUAL_STRING("3.1", lamp.protocolVersion);
    // credentialRef defaults to a hash of the ID and is short enough for NVS (<=15).
    TEST_ASSERT_EQUAL_STRING(credentialRefFor("bf00000000000000aaaa").c_str(), lamp.credentialRef);
    TEST_ASSERT_TRUE(strlen(lamp.credentialRef) <= 15);
    const DeviceConfig& fan = cfg.devices[1];
    TEST_ASSERT_TRUE(fan.params.speedIsEnum);
    TEST_ASSERT_EQUAL_UINT8(3, fan.params.speeds.count);
    TEST_ASSERT_EQUAL_STRING("Breeze", fan.params.modes.labels[0]);
    TEST_ASSERT_EQUAL_STRING("nature", fan.params.modes.values[0]);
    TEST_ASSERT_EQUAL_STRING("sleep", fan.params.modes.labels[1]);
    TEST_ASSERT_EQUAL_UINT8(1, cfg.sceneCount);
    TEST_ASSERT_EQUAL_UINT8(2, cfg.scenes[0].actionCount);
    TEST_ASSERT_EQUAL_INT8(0, cfg.scenes[0].actions[0].power);
    TEST_ASSERT_EQUAL_INT8(1, cfg.scenes[0].actions[1].fanSpeed);
    TEST_ASSERT_EQUAL_INT8(-1, cfg.scenes[0].actions[1].brightness);
}

void test_roundtrip_is_stable() {
    AppConfig a, b;
    configFromJson(kExample, a);
    std::string j1 = configToJson(a);
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::Ok), int(configFromJson(j1, b)));
    std::string j2 = configToJson(b);
    TEST_ASSERT_EQUAL_STRING(j1.c_str(), j2.c_str());
}

void test_serialised_config_contains_no_key_fields() {
    AppConfig a;
    configFromJson(kExample, a);
    std::string j = configToJson(a);
    TEST_ASSERT_NULL(strstr(j.c_str(), "localKey"));
    TEST_ASSERT_NULL(strstr(j.c_str(), "local_key"));
    TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "credentialRef"));
}

void test_migrates_unversioned_document() {
    const char* v0 = R"({"deviceList":[{"id":"bf00000000000000cccc","name":"Old","ip":"192.0.2.5",
                         "profile":"feit-rgbw-v1","protocolVersion":"3.1","type":"light"}]})";
    AppConfig cfg;
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::Migrated), int(configFromJson(v0, cfg)));
    TEST_ASSERT_EQUAL_UINT8(1, cfg.deviceCount);
    TEST_ASSERT_EQUAL_STRING("192.0.2.5", cfg.devices[0].host);
    TEST_ASSERT_NOT_NULL(strstr(configToJson(cfg).c_str(), "\"schemaVersion\":1"));
}

void test_rejects_newer_schema_and_garbage() {
    AppConfig cfg;
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::NewerSchema), int(configFromJson("{\"schemaVersion\":99}", cfg)));
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::ParseError), int(configFromJson("{not json", cfg)));
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::Empty), int(configFromJson("", cfg)));
    TEST_ASSERT_EQUAL_UINT8(0, cfg.deviceCount);
}

void test_device_validation_and_upsert_remove() {
    DeviceConfig d;
    std::string err;
    TEST_ASSERT_FALSE(deviceFromJson("{\"name\":\"x\"}", d, err));
    TEST_ASSERT_FALSE(deviceFromJson("{\"id\":\"a\",\"driver\":\"zigbee\"}", d, err));
    TEST_ASSERT_TRUE(deviceFromJson("{\"id\":\"dev1\",\"name\":\"One\",\"profile\":\"feit-rgbw-v1\"}", d, err));

    AppConfig cfg;
    TEST_ASSERT_EQUAL_INT(0, cfg.upsertDevice(d));
    copyStr(d.name, "Renamed");
    TEST_ASSERT_EQUAL_INT(0, cfg.upsertDevice(d));  // same id -> replace
    TEST_ASSERT_EQUAL_UINT8(1, cfg.deviceCount);
    TEST_ASSERT_EQUAL_STRING("Renamed", cfg.devices[0].name);
    for (int i = 0; i < 20; ++i) {
        DeviceConfig x;
        snprintf(x.id, sizeof(x.id), "dev-%d", i + 2);
        cfg.upsertDevice(x);
    }
    TEST_ASSERT_EQUAL_UINT8(kMaxDevices, cfg.deviceCount);  // bounded
    TEST_ASSERT_TRUE(cfg.removeDevice("dev1"));
    TEST_ASSERT_FALSE(cfg.removeDevice("dev1"));
    TEST_ASSERT_EQUAL_UINT8(kMaxDevices - 1, cfg.deviceCount);
    TEST_ASSERT_EQUAL_STRING("dev-2", cfg.devices[0].id);
}

void test_names_are_truncated_safely() {
    DeviceConfig d;
    std::string err;
    TEST_ASSERT_TRUE(deviceFromJson("{\"id\":\"dev1\",\"name\":\"An extremely long device name that overflows\"}", d, err));
    TEST_ASSERT_EQUAL_UINT32(kNameLen - 1, strlen(d.name));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_parse_example);
    RUN_TEST(test_roundtrip_is_stable);
    RUN_TEST(test_serialised_config_contains_no_key_fields);
    RUN_TEST(test_migrates_unversioned_document);
    RUN_TEST(test_rejects_newer_schema_and_garbage);
    RUN_TEST(test_device_validation_and_upsert_remove);
    RUN_TEST(test_names_are_truncated_safely);
    return UNITY_END();
}
